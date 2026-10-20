#include "RawTables.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace comp {
namespace {

// Where each slider's tables begin, and how many there are, in the order the asset stores them.
constexpr int kWhiteBalanceStart = 0; // 9 × 9: temperature down, tint across
constexpr int kExposureStart = 81;    // −5…5 by half stops
constexpr int kWhitesStart = 102;     // −100…100 by 25
constexpr int kBlacksStart = 111;
constexpr int kSaturationStart = 120;
constexpr int kVibranceStart = 129;
constexpr int kContrastStart = 138;   // 7 brightnesses × 7 values
constexpr int kHighlightsStart = 187;
constexpr int kMixerStart = 285;       // 8 colors x luminance, saturation, hue
constexpr int kCalibrationStart = 405; // six primaries: red, green and blue hue then saturation
constexpr int kParametricStart = 435;
constexpr int kGradingStart = 455;         // 3 blendings x 4 wheels x 36 (12 hues x 3 saturations)
constexpr int kGradingLuminanceStart = 743;  // shadows, darks, lights, highlights

/// The seven picture brightnesses Contrast and Highlights were measured at.
constexpr double kBrightnesses[] = { 53, 80, 104, 130, 160, 190, 224 };
/// The seven slider values the adaptive tables were measured at.
constexpr double kAdaptiveValues[] = { -100, -50, -25, 0, 25, 50, 100 };

QString assetPath;

/// The two entries of `points` (rising) either side of `value`, and how far between them it sits.
std::pair<int, double> between(double value, const QVector<double> &points)
{
    value = std::clamp(value, points.first(), points.last());
    int index = 0;
    while (index < points.size() - 2 && value > points.at(index + 1))
        ++index;
    const double span = points.at(index + 1) - points.at(index);
    return { index, span > 0 ? (value - points.at(index)) / span : 0.0 };
}

double clamp01(double value)
{
    return std::clamp(value, 0.0, 1.0);
}

/// One step's color through its blended tables, on the 17-step grid.
void stageColor(const RawStage &stage, int size, double *color)
{
    double next[3] = { 0, 0, 0 };
    for (int part = 0; part < 8; ++part) {
        const double weight = stage.weight[size_t(part)];
        if (weight == 0)
            continue;
        if (!stage.table[size_t(part)]) {
            for (int channel = 0; channel < 3; ++channel)
                next[channel] += weight * color[channel];
            continue;
        }
        const quint8 *table = stage.table[size_t(part)];
        double fraction[3];
        int corner[3];
        for (int channel = 0; channel < 3; ++channel) {
            const double x = clamp01(color[channel]) * (size - 1);
            corner[channel] = x >= size - 1 ? size - 2 : int(x);
            fraction[channel] = x - corner[channel];
        }
        double looked[3] = { 0, 0, 0 };
        for (int cube = 0; cube < 8; ++cube) {
            const int dr = cube >> 2, dg = (cube >> 1) & 1, db = cube & 1;
            const double w = (dr ? fraction[0] : 1 - fraction[0]) * (dg ? fraction[1] : 1 - fraction[1])
                * (db ? fraction[2] : 1 - fraction[2]);
            if (w == 0)
                continue;
            const quint8 *entry = table + ((size_t(corner[0] + dr) * size + size_t(corner[1] + dg)) * size
                                           + size_t(corner[2] + db)) * 3;
            for (int channel = 0; channel < 3; ++channel)
                looked[channel] += w * entry[channel];
        }
        for (int channel = 0; channel < 3; ++channel)
            next[channel] += weight * looked[channel] / 255.0;
    }
    for (int channel = 0; channel < 3; ++channel)
        color[channel] = clamp01(next[channel]);
}

} // namespace

void RawTables::setAssetPath(const QString &path)
{
    assetPath = path;
}

const RawTables &RawTables::shared()
{
    static RawTables tables;
    static bool tried = false;
    if (!tried) {
        tried = true;
        QStringList candidates;
        if (!assetPath.isEmpty())
            candidates << assetPath;
        if (const QByteArray fromEnv = qgetenv("COMP_RAWTABLES"); !fromEnv.isEmpty())
            candidates << QString::fromLocal8Bit(fromEnv);
        const QString base = QCoreApplication::applicationDirPath();
        candidates << base + QStringLiteral("/assets/rawtables.bin")
                   << base + QStringLiteral("/../assets/rawtables.bin")
#ifdef COMP_ASSET_DIR
                   << QStringLiteral(COMP_ASSET_DIR) + QStringLiteral("/rawtables.bin")
#endif
            ;
        for (const QString &candidate : candidates) {
            if (QFileInfo::exists(candidate) && tables.load(candidate))
                break;
        }
    }
    return tables;
}

bool RawTables::load(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray header = file.read(10);
    if (header.size() != 10 || !header.startsWith("CRT4"))
        return false;
    const auto field = [&header](int at) {
        return int(quint8(header.at(at))) | int(quint8(header.at(at + 1))) << 8;
    };
    const int size = field(4);
    const int count = field(6);
    const int step = field(8);
    if (size != kSize || count <= 0 || step <= 0 || count > 4096)
        return false;
    const QByteArray planes = file.readAll();
    const qint64 cells = qint64(size) * size * size;
    if (planes.size() != count * cells * 3)
        return false;

    // Each channel is stored as the change from the entry before, so the tables come back by running
    // the difference up from the start of each axis.
    m_tables.resize(count * cells * 3);
    const auto *raw = reinterpret_cast<const quint8 *>(planes.constData());
    int level[kSize];
    for (int index = 0; index < kSize; ++index)
        level[index] = int(std::lround(double(index) * 255.0 / double(kSize - 1)));
    for (int table = 0; table < count; ++table) {
        for (int channel = 0; channel < 3; ++channel) {
            const qint64 base = (qint64(table) * 3 + channel) * cells;
            quint8 running = 0;
            for (qint64 cell = 0; cell < cells; ++cell) {
                running = quint8(running + raw[base + cell]);
                const int axis = channel == 0 ? int(cell / (size * size))
                    : channel == 1         ? int((cell / size) % size)
                                           : int(cell % size);
                const int value = level[axis] + int(qint8(running)) * step;
                m_tables[table * cells * 3 + cell * 3 + channel] = quint8(std::clamp(value, 0, 255));
            }
        }
    }
    m_count = count;
    return true;
}

const quint8 *RawTables::table(int index) const
{
    if (index < 0 || index >= m_count)
        return nullptr;
    const qint64 cells = qint64(kSize) * kSize * kSize;
    return m_tables.constData() + qint64(index) * cells * 3;
}

RawStage RawTables::stage(int start, double value, double low, double step, int tables) const
{
    const double position = std::clamp((value - low) / step, 0.0, double(tables - 1));
    const int index = std::min(tables - 2, int(position));
    const double fraction = position - index;
    RawStage out;
    out.table[0] = table(start + index);
    out.weight[0] = float(1.0 - fraction);
    out.table[1] = table(start + index + 1);
    out.weight[1] = float(fraction);
    return out;
}

RawStage RawTables::whiteBalance(double temperature, double tint) const
{
    const double temperaturePosition = std::clamp((temperature + 100.0) / 25.0, 0.0, 8.0);
    const double tintPosition = std::clamp((tint + 100.0) / 25.0, 0.0, 8.0);
    const int down = std::min(7, int(temperaturePosition));
    const int across = std::min(7, int(tintPosition));
    const double df = temperaturePosition - down, af = tintPosition - across;
    RawStage out;
    const int chosen[4] = { down * 9 + across, down * 9 + across + 1, (down + 1) * 9 + across,
                           (down + 1) * 9 + across + 1 };
    const double weights[4] = { (1 - df) * (1 - af), (1 - df) * af, df * (1 - af), df * af };
    for (int slot = 0; slot < 4; ++slot) {
        out.table[size_t(slot)] = table(kWhiteBalanceStart + chosen[slot]);
        out.weight[size_t(slot)] = float(weights[slot]);
    }
    return out;
}

RawStage RawTables::exposure(double stops) const
{
    return stage(kExposureStart, stops, -5.0, 0.5, 21);
}

RawStage RawTables::fifty(int start, double value) const
{
    return stage(start, value, -100.0, 50.0, 5);
}

RawStage RawTables::adaptive(int start, double value, double brightness) const
{
    const auto row = between(brightness, QVector<double>(std::begin(kBrightnesses), std::end(kBrightnesses)));
    const auto column = between(value, QVector<double>(std::begin(kAdaptiveValues), std::end(kAdaptiveValues)));
    const int width = 7;
    const int base = start + row.first * width + column.first;
    const double down = row.second, across = column.second;
    RawStage out;
    const int chosen[4] = { base, base + 1, base + width, base + width + 1 };
    const double weights[4] = { (1 - down) * (1 - across), (1 - down) * across, down * (1 - across), down * across };
    for (int slot = 0; slot < 4; ++slot) {
        out.table[size_t(slot)] = table(chosen[slot]);
        out.weight[size_t(slot)] = float(weights[slot]);
    }
    return out;
}

QVector<RawStage> RawTables::stages(double exposureStops, double contrast, double highlights, double shadows,
                                    double whites, double blacks, double temperature, double tint, double vibrance,
                                    double saturation, const RawBrightness &brightness,
                                    const std::array<double, 6> &calibration,
                                    const std::array<double, 4> &curve,
                                    const std::array<double, 24> &mixer, const Grading &grading) const
{
    QVector<RawStage> stages;
    if (!valid())
        return stages;
    // Calibration first: the picture primaries, before anything else touches the color.
    for (int index = 0; index < 6; ++index) {
        if (calibration[size_t(index)] != 0)
            stages.push_back(fifty(kCalibrationStart + index * 5, calibration[size_t(index)]));
    }
    // Camera Raw's order: exposure, white balance, then Light from the top down, then Color. Shadows
    // adapts region by region and is a pass of its own, so it is not one of these.
    Q_UNUSED(shadows);
    if (exposureStops != 0)
        stages.push_back(exposure(exposureStops));
    if (temperature != 0 || tint != 0)
        stages.push_back(whiteBalance(temperature, tint));
    if (contrast != 0)
        stages.push_back(adaptive(kContrastStart, contrast, brightness.brightest));
    if (highlights != 0)
        stages.push_back(adaptive(kHighlightsStart, highlights, brightness.logBrightest));
    if (whites != 0)
        stages.push_back(stage(kWhitesStart, whites, -100.0, 25.0, 9));
    if (blacks != 0)
        stages.push_back(stage(kBlacksStart, blacks, -100.0, 25.0, 9));
    if (saturation != 0)
        stages.push_back(stage(kSaturationStart, saturation, -100.0, 25.0, 9));
    if (vibrance != 0)
        stages.push_back(stage(kVibranceStart, vibrance, -100.0, 25.0, 9));
    // The Color Mixer: luminance, saturation and hue for the eight colors, in that order.
    for (int index = 0; index < 24; ++index) {
        if (mixer[size_t(index)] != 0)
            stages.push_back(fifty(kMixerStart + index * 5, mixer[size_t(index)]));
    }
    // Color Grading, after the mixer and under the curve.
    for (const RawStage &stage : gradingStages(grading))
        stages.push_back(stage);
    // The parametric curve last, where it draws over everything else.
    for (int index = 0; index < 4; ++index) {
        if (curve[size_t(index)] != 0)
            stages.push_back(fifty(kParametricStart + index * 5, curve[size_t(index)]));
    }
    return stages;
}

int RawTables::stagesBeforeShadows(double exposureStops, double contrast, double highlights, double temperature,
                                   double tint) const
{
    if (!valid())
        return 0;
    int count = 0;
    if (exposureStops != 0)
        ++count;
    if (temperature != 0 || tint != 0)
        ++count;
    if (contrast != 0)
        ++count;
    if (highlights != 0)
        ++count;
    return count;
}
QVector<RawStage> RawTables::gradingStages(const Grading &grading) const
{
    QVector<RawStage> stages;
    if (!valid())
        return stages;
    // The luminance sliders first, in the order that composes like Camera Raw luminance.
    for (int index = 0; index < 4; ++index) {
        if (grading.luminance[size_t(index)] != 0)
            stages.push_back(fifty(kGradingLuminanceStart + index * 5, grading.luminance[size_t(index)]));
    }
    const double balance = grading.balance / 100.0;
    const double highlightShare = std::max(0.0, balance < 0 ? 1 + 1.4 * balance : 1 + 2 * balance);
    const double shadowShare = std::max(0.0, balance < 0 ? 1 - 1.2 * balance : 1 - 1.4 * balance);
    // Blending 0, 50 and 100, and how far between the two either side.
    const QVector<double> blendPoints = { 0, 50, 100 };
    const auto blend = between(grading.blending, blendPoints);
    const auto section = [](int blendIndex, int wheel) {
        if (blendIndex == 0)
            return kGradingStart + wheel * 36;
        if (blendIndex == 1)
            return kGradingStart + 72 + wheel * 36;
        return kGradingStart + 216 + wheel * 36;
    };
    struct WheelSpec {
        int wheel;
        int color; // shadows, midtones, highlights, global by the hue table order
        double share;
        bool blends;
    };
    // Global and midtones are measured at Photoshop default Blending; shadows and highlights take the
    // balance and are blended between the measured sets.
    const WheelSpec specs[4] = { { 3, 3, 1.0, false }, { 2, 2, 1.0, false },
                                 { 1, 1, highlightShare, true }, { 0, 0, shadowShare, true } };
    const QVector<double> saturationPoints = { 0, 25, 50, 100 };
    for (const WheelSpec &spec : specs) {
        const double saturation = grading.saturation[size_t(spec.color)] * spec.share;
        if (!(saturation > 0))
            continue;
        double position = std::fmod(grading.hue[size_t(spec.color)], 360.0);
        if (position < 0)
            position += 360.0;
        position /= 30.0;
        const int first = int(position) % 12;
        const int second = (first + 1) % 12;
        const double around = position - std::floor(position);
        const auto level = between(saturation, saturationPoints);
        RawStage stage;
        int slot = 0;
        const int blendings[2] = { spec.blends ? blend.first : 1, spec.blends ? blend.first + 1 : 1 };
        const double blendWeights[2] = { spec.blends ? 1 - blend.second : 1.0, spec.blends ? blend.second : 0.0 };
        for (int blendSlot = 0; blendSlot < 2 && slot < 8; ++blendSlot) {
            if (blendWeights[blendSlot] == 0)
                continue;
            const int base = section(blendings[blendSlot], spec.wheel);
            for (int hueSlot = 0; hueSlot < 2 && slot < 8; ++hueSlot) {
                const int hue = hueSlot == 0 ? first : second;
                const double hueWeight = hueSlot == 0 ? 1 - around : around;
                for (int saturationSlot = 0; saturationSlot < 2 && slot < 8; ++saturationSlot) {
                    if (hueWeight == 0)
                        continue;
                    const int levelIndex = level.first + saturationSlot;
                    const double levelWeight = saturationSlot == 0 ? 1 - level.second : level.second;
                    if (levelWeight == 0)
                        continue;
                    // Below 25 the lower table is no change at all.
                    stage.table[size_t(slot)] = levelIndex == 0 ? nullptr : table(base + hue * 3 + levelIndex - 1);
                    stage.weight[size_t(slot)] = float(blendWeights[blendSlot] * hueWeight * levelWeight);
                    ++slot;
                }
            }
        }
        stages.push_back(stage);
    }
    return stages;
}
QVector<float> RawTables::compose(const QVector<RawStage> &stages) const
{
    if (stages.isEmpty() || !valid())
        return {};
    const int grid = kGrid;
    QVector<float> out(grid * grid * grid * 3, 0.0f);
    for (int red = 0; red < grid; ++red) {
        for (int green = 0; green < grid; ++green) {
            for (int blue = 0; blue < grid; ++blue) {
                double color[3] = { double(red) / (grid - 1), double(green) / (grid - 1), double(blue) / (grid - 1) };
                for (const RawStage &stage : stages)
                    stageColor(stage, kSize, color);
                float *entry = out.data() + ((size_t(red) * grid + green) * grid + blue) * 3;
                entry[0] = float(color[0]);
                entry[1] = float(color[1]);
                entry[2] = float(color[2]);
            }
        }
    }
    return out;
}

void RawTables::lookup(const float *table, int grid, double *red, double *green, double *blue)
{
    const double in[3] = { *red, *green, *blue };
    double fraction[3], out[3] = { 0, 0, 0 };
    int corner[3];
    for (int channel = 0; channel < 3; ++channel) {
        const double x = clamp01(in[channel]) * (grid - 1);
        corner[channel] = x >= grid - 1 ? grid - 2 : int(x);
        fraction[channel] = x - corner[channel];
    }
    for (int cube = 0; cube < 8; ++cube) {
        const int dr = cube >> 2, dg = (cube >> 1) & 1, db = cube & 1;
        const double w = (dr ? fraction[0] : 1 - fraction[0]) * (dg ? fraction[1] : 1 - fraction[1])
            * (db ? fraction[2] : 1 - fraction[2]);
        if (w == 0)
            continue;
        const float *entry = table + ((size_t(corner[0] + dr) * grid + size_t(corner[1] + dg)) * grid
                                      + size_t(corner[2] + db)) * 3;
        for (int channel = 0; channel < 3; ++channel)
            out[channel] += w * entry[channel];
    }
    *red = clamp01(out[0]);
    *green = clamp01(out[1]);
    *blue = clamp01(out[2]);
}

void RawTables::apply(QImage &pixels, const float *table, int grid, int clipping)
{
    if (table && grid != kGrid)
        return;
    for (int y = 0; y < pixels.height(); ++y) {
        quint8 *line = pixels.scanLine(y);
        for (int x = 0; x < pixels.width(); ++x) {
            quint8 *pixel = line + x * 4;
            const double alpha = pixel[3];
            if (alpha == 0)
                continue;
            // The tables read straight sRGB, so the premultiplied bytes come undone first.
            double red = std::min(255.0, pixel[0] * 255.0 / alpha) / 255.0;
            double green = std::min(255.0, pixel[1] * 255.0 / alpha) / 255.0;
            double blue = std::min(255.0, pixel[2] * 255.0 / alpha) / 255.0;
            if (table)
                lookup(table, grid, &red, &green, &blue);
            if (clipping == 1) {
                red = red >= 254.5 / 255.0 ? 1.0 : 0.0;
                green = green >= 254.5 / 255.0 ? 1.0 : 0.0;
                blue = blue >= 254.5 / 255.0 ? 1.0 : 0.0;
            } else if (clipping == 2) {
                const bool redCrushed = red <= 0.5 / 255.0, greenCrushed = green <= 0.5 / 255.0,
                           blueCrushed = blue <= 0.5 / 255.0;
                if (redCrushed || greenCrushed || blueCrushed) {
                    red = redCrushed ? 0.0 : 1.0;
                    green = greenCrushed ? 0.0 : 1.0;
                    blue = blueCrushed ? 0.0 : 1.0;
                } else {
                    red = green = blue = 1.0;
                }
            }
            const auto premultiply = [alpha](double value) {
                return quint8(std::min(alpha, std::max(0.0, std::round(value * alpha))));
            };
            pixel[0] = premultiply(red);
            pixel[1] = premultiply(green);
            pixel[2] = premultiply(blue);
        }
    }
}

void RawTables::applyWide(QImage &pixels, const float *table, int grid)
{
    if (!table || grid != kGrid || pixels.format() != QImage::Format_RGBA64_Premultiplied)
        return;
    for (int y = 0; y < pixels.height(); ++y) {
        quint16 *line = reinterpret_cast<quint16 *>(pixels.scanLine(y));
        for (int x = 0; x < pixels.width(); ++x) {
            quint16 *pixel = line + x * 4;
            const double alpha = pixel[3];
            if (alpha == 0)
                continue;
            double red = std::min(65535.0, pixel[0] * 65535.0 / alpha) / 65535.0;
            double green = std::min(65535.0, pixel[1] * 65535.0 / alpha) / 65535.0;
            double blue = std::min(65535.0, pixel[2] * 65535.0 / alpha) / 65535.0;
            lookup(table, grid, &red, &green, &blue);
            const auto premultiply = [alpha](double value) {
                return quint16(std::min(alpha, std::max(0.0, std::round(value * alpha))));
            };
            pixel[0] = premultiply(red);
            pixel[1] = premultiply(green);
            pixel[2] = premultiply(blue);
        }
    }
}
RawBrightness RawTables::brightness(const QImage &pixels)
{
    RawBrightness out;
    if (pixels.isNull())
        return out;
    double decode[256];
    for (int level = 0; level < 256; ++level) {
        const double value = level / 255.0;
        decode[level] = value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
    }
    const bool premultiplied = pixels.format() == QImage::Format_RGBA8888_Premultiplied;
    double brightest = 0, luminance = 0, logBrightest = 0, weight = 0;
    for (int y = 0; y < pixels.height(); ++y) {
        const quint8 *line = pixels.constScanLine(y);
        for (int x = 0; x < pixels.width(); ++x) {
            const quint8 *pixel = line + x * 4;
            const double alpha = pixel[3];
            if (alpha == 0)
                continue;
            const auto channel = [&](int index) {
                return premultiplied ? std::min(255.0, pixel[index] * 255.0 / alpha) : double(pixel[index]);
            };
            const double red = decode[int(channel(0))], green = decode[int(channel(1))], blue = decode[int(channel(2))];
            const double top = std::max({ red, green, blue });
            const double w = alpha / 255.0;
            brightest += w * top;
            luminance += w * (0.2126 * red + 0.7152 * green + 0.0722 * blue);
            logBrightest += w * std::log(top + 3e-4);
            weight += w;
        }
    }
    if (weight > 0) {
        // The mean brightest and the log-average, both back to sRGB levels; Highlights reads the log
        // average because that is what makes it adapt the way Camera Raw's does.
        out.brightest = std::clamp(std::pow(brightest / weight, 1.0 / 2.2) * 255.0, 0.0, 255.0);
        out.luminance = std::clamp(std::pow(luminance / weight, 1.0 / 2.2) * 255.0, 0.0, 255.0);
        out.logBrightest = std::clamp(std::pow(std::exp(logBrightest / weight), 1.0 / 2.2) * 255.0, 0.0, 255.0);
    }
    return out;
}

} // namespace comp
