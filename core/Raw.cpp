#include "Raw.h"

#include "RawTables.h"
#include "RawShadows.h"

#include "Surface.h"
#include "kernels/DitherPixels.h"

#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace comp {
namespace {

// --- TIFF, which DNG is a dialect of -------------------------------------------------

constexpr quint16 kTagImageWidth = 256;
constexpr quint16 kTagImageLength = 257;
constexpr quint16 kTagBitsPerSample = 258;
constexpr quint16 kTagCompression = 259;
constexpr quint16 kTagPhotometric = 262;
constexpr quint16 kTagStripOffsets = 273;
constexpr quint16 kTagSamplesPerPixel = 277;
constexpr quint16 kTagRowsPerStrip = 278;
constexpr quint16 kTagStripByteCounts = 279;
constexpr quint16 kTagSubIfds = 330;
constexpr quint16 kTagCfaRepeatDim = 33421;
constexpr quint16 kTagCfaPattern = 33422;
constexpr quint16 kTagAsShotNeutral = 50728;
constexpr quint16 kTagBlackLevel = 50714;
constexpr quint16 kTagWhiteLevel = 50717;
constexpr quint16 kTagActiveArea = 50829;
constexpr quint16 kTagDefaultCropOrigin = 50719;
constexpr quint16 kTagDefaultCropSize = 50720;
constexpr quint16 kTagModel = 50708;

constexpr quint16 kPhotometricCfa = 32803;
constexpr quint16 kPhotometricLinearRaw = 34892;
constexpr quint16 kCompressionNone = 1;

struct Reader {
    QByteArray data;
    bool little = true;

    bool ok(qsizetype at, qsizetype count) const
    {
        return at >= 0 && count >= 0 && at + count <= data.size();
    }
    quint16 u16(qsizetype at) const
    {
        const auto *p = reinterpret_cast<const uchar *>(data.constData() + at);
        return little ? quint16(p[0] | (p[1] << 8)) : quint16((p[0] << 8) | p[1]);
    }
    quint32 u32(qsizetype at) const
    {
        const auto *p = reinterpret_cast<const uchar *>(data.constData() + at);
        return little ? (quint32(p[0]) | (quint32(p[1]) << 8) | (quint32(p[2]) << 16) | (quint32(p[3]) << 24))
                      : ((quint32(p[0]) << 24) | (quint32(p[1]) << 16) | (quint32(p[2]) << 8) | quint32(p[3]));
    }
    float f32(qsizetype at) const
    {
        const quint32 bits = u32(at);
        float value = 0.0f;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }
};

struct Entry {
    quint16 tag = 0;
    quint16 type = 0;
    quint32 count = 0;
    quint32 value = 0;
};

struct Ifd {
    QVector<Entry> entries;
    const Entry *find(quint16 tag) const
    {
        for (const Entry &entry : entries) {
            if (entry.tag == tag)
                return &entry;
        }
        return nullptr;
    }
};

qsizetype typeSize(quint16 type)
{
    switch (type) {
    case 1: // BYTE
    case 2: // ASCII
    case 6: // SBYTE
    case 7: // UNDEFINED
        return 1;
    case 3: // SHORT
    case 8: // SSHORT
        return 2;
    case 4: // LONG
    case 9: // SLONG
    case 11: // FLOAT
        return 4;
    case 5: // RATIONAL
    case 10: // SRATIONAL
    case 12: // DOUBLE
        return 8;
    default:
        return 0;
    }
}

std::optional<Ifd> readIfd(const Reader &reader, quint32 offset)
{
    if (!reader.ok(offset, 2))
        return std::nullopt;
    const quint16 count = reader.u16(offset);
    if (count == 0 || count > 4096)
        return std::nullopt;
    Ifd ifd;
    ifd.entries.reserve(count);
    for (quint16 i = 0; i < count; ++i) {
        const qsizetype at = qsizetype(offset) + 2 + qsizetype(i) * 12;
        if (!reader.ok(at, 12))
            return std::nullopt;
        Entry entry;
        entry.tag = reader.u16(at);
        entry.type = reader.u16(at + 2);
        entry.count = reader.u32(at + 4);
        entry.value = reader.u32(at + 8);
        ifd.entries.push_back(entry);
    }
    return ifd;
}

/// A tag's values as doubles, whether stored inline or behind an offset.
QVector<double> numbers(const Reader &reader, const Entry *entry)
{
    QVector<double> out;
    if (!entry)
        return out;
    const qsizetype size = typeSize(entry->type);
    if (size == 0 || entry->count > 4096)
        return out;
    const qsizetype total = size * qsizetype(entry->count);
    const qsizetype at = total <= 4 ? 0 : qsizetype(entry->value);
    if (total > 4 && !reader.ok(at, total))
        return out;
    // The bytes of an inline value live in the entry itself, which the caller has already read.
    const qsizetype base = total <= 4 ? 0 : at;
    out.reserve(int(entry->count));
    for (quint32 i = 0; i < entry->count; ++i) {
        const qsizetype here = base + qsizetype(i) * size;
        switch (entry->type) {
        case 1:
        case 7:
            out.push_back(total <= 4 ? double((entry->value >> (8 * i)) & 0xff) : double(uchar(reader.data[here])));
            break;
        case 3:
            out.push_back(double(total <= 4 ? (reader.little ? ((entry->value >> (16 * i)) & 0xffff)
                                                              : ((entry->value >> (16 * (1 - i))) & 0xffff))
                                              : reader.u16(here)));
            break;
        case 4:
            out.push_back(double(total <= 4 ? entry->value : reader.u32(here)));
            break;
        case 5: {
            const quint32 numerator = total <= 4 ? 0 : reader.u32(here);
            const quint32 denominator = total <= 4 ? 1 : reader.u32(here + 4);
            out.push_back(denominator ? double(numerator) / double(denominator) : 0.0);
            break;
        }
        case 11:
            out.push_back(total <= 4 ? 0.0 : double(reader.f32(here)));
            break;
        default:
            out.push_back(0.0);
            break;
        }
    }
    return out;
}

double first(const QVector<double> &values, double fallback = 0.0)
{
    return values.isEmpty() ? fallback : values.first();
}

/// sRGB's encoding, the same curve the filters use.
double encodeSrgb(double linear)
{
    const double magnitude = std::abs(linear);
    const double encoded = magnitude <= 0.0031308 ? magnitude * 12.92 : 1.055 * std::pow(magnitude, 1 / 2.4) - 0.055;
    return linear < 0 ? -encoded : encoded;
}

/// A black body's color as gains, the approximation photographers' temperature sliders use.
void kelvinGains(double kelvin, double *red, double *green, double *blue)
{
    const double t = std::clamp(kelvin, 1000.0, 40000.0) / 100.0;
    double r, g, b;
    if (t <= 66) {
        r = 255;
        g = 99.4708025861 * std::log(t) - 161.1195681661;
        b = t <= 19 ? 0 : 138.5177312231 * std::log(t - 10) - 305.0447927307;
    } else {
        r = 329.698727446 * std::pow(t - 60, -0.1332047592);
        g = 288.1221695283 * std::pow(t - 60, -0.0755148492);
        b = 255;
    }
    *red = std::clamp(r, 0.0, 255.0) / 255.0;
    *green = std::clamp(g, 0.0, 255.0) / 255.0;
    *blue = std::clamp(b, 0.0, 255.0) / 255.0;
}

struct Cfa {
    int width = 0;  // pattern repeats across
    int height = 0; // and down
    QVector<int> cells; // 0 red, 1 green, 2 blue, row major

    int at(int x, int y) const
    {
        if (cells.isEmpty())
            return 1;
        return cells[(y % height) * width + (x % width)];
    }
};

} // namespace

bool RawDevelopSettings::isAsShot() const
{
    return exposure == 0.0f && boost == 1.0f && contrast == 0.0f && highlights == 0.0f && shadows == 0.0f
        && whites == 0.0f && blacks == 0.0f && temperature == 0.0f && tint == 0.0f && vibrance == 0.0f
        && saturation == 0.0f && calibrationRedHue == 0.0f && calibrationRedSaturation == 0.0f
        && calibrationGreenHue == 0.0f && calibrationGreenSaturation == 0.0f && calibrationBlueHue == 0.0f
        && calibrationBlueSaturation == 0.0f && curveShadows == 0.0f && curveDarks == 0.0f && curveLights == 0.0f
        && curveHighlights == 0.0f && curveShadowSplit == 25.0f && curveMidtoneSplit == 50.0f
        && curveHighlightSplit == 75.0f && grading.hue == std::array<double, 4>{} && grading.saturation == std::array<double, 4>{}
        && grading.luminance == std::array<double, 4>{} && grading.balance == 0 && grading.blending == 50
        && !rawEffectsActive(effects) && !rawOpticsActive(optics)
        && !rawDetailActive(detail) && !rawGeometryActive(geometry) && pointCurve.isEmpty()
        && noiseReduction == asShotNoiseReduction
        && lensCorrection == asShotLensCorrection && highlightRecovery == asShotHighlightRecovery;
}

void RawDevelopSettings::reset()
{
    // Reset goes back to the camera's own reading, which is every slider at zero.
    exposure = 0.0f;
    boost = 1.0f;
    contrast = 0.0f;
    highlights = 0.0f;
    shadows = 0.0f;
    whites = 0.0f;
    blacks = 0.0f;
    temperature = 0.0f;
    tint = 0.0f;
    vibrance = 0.0f;
    saturation = 0.0f;
    mixerHue.fill(0.0f);
    mixerSaturation.fill(0.0f);
    mixerLuminance.fill(0.0f);
    calibrationRedHue = 0.0f;
    calibrationRedSaturation = 0.0f;
    calibrationGreenHue = 0.0f;
    calibrationGreenSaturation = 0.0f;
    calibrationBlueHue = 0.0f;
    calibrationBlueSaturation = 0.0f;
    curveShadows = 0.0f;
    curveDarks = 0.0f;
    curveLights = 0.0f;
    curveHighlights = 0.0f;
    grading = RawTables::Grading();
    effects = RawEffectSettings();
    optics = RawOpticsSettings();
    detail = RawDetailSettings();
    pointCurve.clear();
    geometry = RawGeometrySettings();
    noiseReduction = asShotNoiseReduction;
    lensCorrection = asShotLensCorrection;
    highlightRecovery = asShotHighlightRecovery;
}

QImage applyRawDevelop(const QImage &image, const RawDevelopSettings &settings)
{
    const RawTables &tables = RawTables::shared();
    if (image.isNull() || !tables.valid())
        return image;
    // The measured tables read premultiplied pixels, as `adjust_camera_raw` does.
    const QImage premultiplied = image.format() == QImage::Format_RGBA8888_Premultiplied
        ? image
        : image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    // Calibration runs first and the parametric curve last, as Camera Raw orders them.
    const std::array<double, 6> calibration = { settings.calibrationRedHue, settings.calibrationRedSaturation,
                                                settings.calibrationGreenHue, settings.calibrationGreenSaturation,
                                                settings.calibrationBlueHue, settings.calibrationBlueSaturation };
    const bool measuredDividers = settings.curveShadowSplit == 25.0f && settings.curveMidtoneSplit == 50.0f
        && settings.curveHighlightSplit == 75.0f;
    // All four tones hang off the measured dividers: moved from them, the curve needs its own pass.
    const std::array<double, 4> curveUsed = measuredDividers
        ? std::array<double, 4>{ settings.curveShadows, settings.curveDarks, settings.curveLights,
                                 settings.curveHighlights }
        : std::array<double, 4>{};
    // The Color Mixer: luminance, then saturation, then hue, eight colors each.
    std::array<double, 24> mixer{};
    for (int index = 0; index < 8; ++index) {
        mixer[size_t(index)] = settings.mixerLuminance[size_t(index)];
        mixer[size_t(8 + index)] = settings.mixerSaturation[size_t(index)];
        mixer[size_t(16 + index)] = settings.mixerHue[size_t(index)];
    }    const QVector<RawStage> stages = tables.stages(
        settings.exposure, settings.contrast, settings.highlights, settings.shadows, settings.whites,
        settings.blacks, settings.temperature, settings.tint, settings.vibrance, settings.saturation,
        RawTables::brightness(premultiplied), calibration, curveUsed, mixer, settings.grading);
    const RawShadows &shadows = RawShadows::shared();
    const bool lifting = settings.shadows != 0 && shadows.valid();
    // Nothing to do only when the sliders, the shadows, the curve and every effect pass are all at
    // rest: a setting that lives in one of those passes still has work to do even when no slider is.
    if (stages.isEmpty() && !lifting && settings.pointCurve.isEmpty() && !rawEffectsActive(settings.effects)
        && !rawOpticsActive(settings.optics) && !rawDetailActive(settings.detail))
        return image;
    QImage graded = premultiplied;
    const auto applyStages = [&tables, &graded](const QVector<RawStage> &part) {
        if (part.isEmpty())
            return;
        const QVector<float> composed = tables.compose(part);
        if (!composed.isEmpty())
            RawTables::apply(graded, composed.constData());
    };
    if (lifting) {
        // Shadows adapts region by region, so it runs between the stages before it and the rest, the
        // way Camera Raw orders them.
        const int before = tables.stagesBeforeShadows(settings.exposure, settings.contrast, settings.highlights,
                                                      settings.temperature, settings.tint);
        applyStages(stages.mid(0, before));
        shadows.apply(graded, settings.shadows);
        applyStages(stages.mid(before));
    } else {
        applyStages(stages);
    }
    // The point curve sits between the sliders and the effects, as it does in Camera Raw.
    if (!settings.pointCurve.isEmpty()) {
        const CurveTable table = curveTable(settings.pointCurve);
        applyCurve(graded, table);
    }
    // Camera Raw applies the effects and the grain after the sliders, then the optics.
    applyRawEffects(graded, settings.effects);
    applyRawOptics(graded, settings.optics);
    applyRawDetail(graded, settings.detail);
    // Geometry warps the whole picture, so it comes last: what the sliders and the effects made is
    // what gets straightened.
    if (rawGeometryActive(settings.geometry))
        graded = applyRawGeometry(graded, settings.geometry);
    return graded.format() == QImage::Format_RGBA8888 ? graded : graded.convertToFormat(QImage::Format_RGBA8888);
}

bool isRawFile(const QString &path)
{
    static const QStringList extensions = {
        QStringLiteral("dng"), QStringLiteral("cr2"), QStringLiteral("cr3"), QStringLiteral("nef"),
        QStringLiteral("arw"), QStringLiteral("raf"), QStringLiteral("orf"), QStringLiteral("rw2"),
        QStringLiteral("pef"), QStringLiteral("srw"), QStringLiteral("raw"), QStringLiteral("iiq"),
    };
    return extensions.contains(QFileInfo(path).suffix().toLower());
}

std::optional<RawInfo> readRawInfo(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("That file could not be opened.");
        return std::nullopt;
    }
    Reader reader;
    reader.data = file.readAll();
    if (reader.data.size() < 16) {
        if (error)
            *error = QStringLiteral("That file is too short to be a camera raw.");
        return std::nullopt;
    }
    const QByteArray header = reader.data.left(2);
    if (header != "II" && header != "MM") {
        if (error)
            *error = QFileInfo(path).suffix().compare(QStringLiteral("dng"), Qt::CaseInsensitive) == 0
                ? QStringLiteral("That DNG is not a TIFF-based file this build reads.")
                : QStringLiteral("%1 raws are not decoded yet: convert to DNG (uncompressed) first.")
                      .arg(QFileInfo(path).suffix().toUpper());
        return std::nullopt;
    }
    reader.little = header == "II";
    if (reader.u16(2) != 42) {
        if (error)
            *error = QStringLiteral("That DNG does not start with a TIFF header.");
        return std::nullopt;
    }
    const auto top = readIfd(reader, reader.u32(4));
    if (!top) {
        if (error)
            *error = QStringLiteral("That DNG's directory could not be read.");
        return std::nullopt;
    }

    // The raw pixels live either in the top directory or in a sub-IFD, whichever says it is CFA.
    QVector<Ifd> candidates;
    candidates.push_back(*top);
    if (const Entry *sub = top->find(kTagSubIfds)) {
        const QVector<double> offsets = numbers(reader, sub);
        for (double offset : offsets) {
            if (auto ifd = readIfd(reader, quint32(offset)))
                candidates.push_back(*ifd);
        }
    }
    const Ifd *raw = nullptr;
    for (const Ifd &ifd : candidates) {
        if (const Entry *photo = ifd.find(kTagPhotometric)) {
            const double value = first(numbers(reader, photo), -1);
            if (value == kPhotometricCfa || value == kPhotometricLinearRaw) {
                raw = &ifd;
                break;
            }
        }
    }
    if (!raw) {
        if (error)
            *error = QStringLiteral("That DNG holds a preview but no raw pixels this build reads.");
        return std::nullopt;
    }

    RawInfo info;
    const int width = int(first(numbers(reader, raw->find(kTagImageWidth))));
    const int height = int(first(numbers(reader, raw->find(kTagImageLength))));
    info.size = QSize(width, height);
    info.bitsPerSample = quint16(first(numbers(reader, raw->find(kTagBitsPerSample))));
    info.compression = quint16(first(numbers(reader, raw->find(kTagCompression)), kCompressionNone));
    const QVector<double> model = numbers(reader, raw->find(kTagModel));
    if (!model.isEmpty()) {
        QByteArray text(reinterpret_cast<const char *>(model.constData()), model.size());
        info.model = QString::fromLatin1(text.constData());
    }
    const QVector<double> neutral = numbers(reader, raw->find(kTagAsShotNeutral));
    if (neutral.size() == 3 && neutral[1] > 0) {
        const double r = std::max(0.05, std::min(20.0, neutral[0] / neutral[1]));
        const double b = std::max(0.05, std::min(20.0, neutral[2] / neutral[1]));
        // A neutral grey read through the camera becomes that ratio of gains. The reading maps to
        // Kelvin symmetrically in stops, so a file that says the light was neutral lands on 6500 K
        // rather than a step to one side of it.
        info.asShotTemperature = float(std::clamp(6500.0 - 1200.0 * std::log2(b / r), 2000.0, 12000.0));
        info.asShotTint = float(std::clamp((r - b) * 60.0, -100.0, 100.0));
    }
    // Noise reduction and highlight recovery are done here, so every file can use them; lens
    // correction needs the profile in the file, which is not parsed yet.
    info.supportsNoiseReduction = true;
    info.supportsHighlightRecovery = true;
    info.supportsLensCorrection = false;
    info.canDecode = width > 0 && height > 0 && info.bitsPerSample >= 8 && info.compression == kCompressionNone;
    if (!info.canDecode) {
        info.problem = info.compression == kCompressionNone
            ? QStringLiteral("That DNG's pixels are not in a form this build decodes.")
            : QStringLiteral("That DNG is compressed; only uncompressed DNG is decoded yet.");
    }
    return info;
}

std::optional<QImage> developRaw(const QString &path, const RawDevelopSettings &settings, bool sixteenBit,
                                 QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("That file could not be opened.");
        return std::nullopt;
    }
    Reader reader;
    reader.data = file.readAll();
    if (reader.data.size() < 16) {
        if (error)
            *error = QStringLiteral("That file is too short to be a camera raw.");
        return std::nullopt;
    }
    const QByteArray header = reader.data.left(2);
    if (header != "II" && header != "MM") {
        if (error)
            *error = QStringLiteral("That raw format is not decoded yet: convert it to an uncompressed DNG first.");
        return std::nullopt;
    }
    reader.little = header == "II";
    const auto top = readIfd(reader, reader.u32(4));
    if (!top) {
        if (error)
            *error = QStringLiteral("That DNG's directory could not be read.");
        return std::nullopt;
    }
    QVector<Ifd> candidates;
    candidates.push_back(*top);
    if (const Entry *sub = top->find(kTagSubIfds)) {
        for (double offset : numbers(reader, sub)) {
            if (auto ifd = readIfd(reader, quint32(offset)))
                candidates.push_back(*ifd);
        }
    }
    const Ifd *raw = nullptr;
    for (const Ifd &ifd : candidates) {
        if (const Entry *photo = ifd.find(kTagPhotometric)) {
            const double value = first(numbers(reader, photo), -1);
            if (value == kPhotometricCfa || value == kPhotometricLinearRaw) {
                raw = &ifd;
                break;
            }
        }
    }
    if (!raw) {
        if (error)
            *error = QStringLiteral("That DNG holds a preview but no raw pixels this build reads.");
        return std::nullopt;
    }
    const int rawWidth = int(first(numbers(reader, raw->find(kTagImageWidth))));
    const int rawHeight = int(first(numbers(reader, raw->find(kTagImageLength))));
    const int bits = int(first(numbers(reader, raw->find(kTagBitsPerSample)), 16));
    const int compression = int(first(numbers(reader, raw->find(kTagCompression)), kCompressionNone));
    if (rawWidth <= 0 || rawHeight <= 0 || compression != kCompressionNone) {
        if (error)
            *error = compression == kCompressionNone
                ? QStringLiteral("That DNG has no usable frame.")
                : QStringLiteral("That DNG is compressed; only uncompressed DNG is decoded yet.");
        return std::nullopt;
    }

    // Raw samples, one a photosite.
    const QVector<double> offsets = numbers(reader, raw->find(kTagStripOffsets));
    const QVector<double> counts = numbers(reader, raw->find(kTagStripByteCounts));
    const int rowsPerStrip = int(first(numbers(reader, raw->find(kTagRowsPerStrip)), rawHeight));
    QVector<quint16> samples(rawWidth * rawHeight, 0);
    if (offsets.isEmpty() || counts.isEmpty() || rowsPerStrip <= 0) {
        if (error)
            *error = QStringLiteral("That DNG's pixels are stored in a way this build does not read.");
        return std::nullopt;
    }
    int row = 0;
    for (int strip = 0; strip < offsets.size() && row < rawHeight; ++strip) {
        const qsizetype at = qsizetype(offsets[strip]);
        const qsizetype bytes = qsizetype(counts.value(strip));
        if (!reader.ok(at, bytes)) {
            if (error)
                *error = QStringLiteral("That DNG's pixel data is cut short.");
            return std::nullopt;
        }
        const int rows = std::min(rowsPerStrip, rawHeight - row);
        for (int y = 0; y < rows; ++y) {
            for (int x = 0; x < rawWidth; ++x) {
                const qsizetype here = at + (qsizetype(y) * rawWidth + x) * (bits > 8 ? 2 : 1);
                if (!reader.ok(here, bits > 8 ? 2 : 1))
                    break;
                samples[size_t(row + y) * size_t(rawWidth) + size_t(x)] =
                    bits > 8 ? reader.u16(here) : quint16(reader.data[here]);
            }
        }
        row += rows;
    }

    const double black = first(numbers(reader, raw->find(kTagBlackLevel)), 0.0);
    const double white = first(numbers(reader, raw->find(kTagWhiteLevel)), double((1 << bits) - 1));
    const double span = std::max(1.0, white - black);

    Cfa cfa;
    const QVector<double> repeat = numbers(reader, raw->find(kTagCfaRepeatDim));
    const QVector<double> pattern = numbers(reader, raw->find(kTagCfaPattern));
    if (repeat.size() == 2 && pattern.size() == int(repeat[0] * repeat[1])) {
        cfa.width = int(repeat[0]);
        cfa.height = int(repeat[1]);
        for (double cell : pattern)
            cfa.cells.push_back(int(cell));
    } else {
        cfa.width = cfa.height = 2;
        cfa.cells = { 0, 1, 1, 2 }; // RGGB, the common case
    }

    // Bilinear demosaic straight into linear RGB.
    QVector<float> rgb(size_t(rawWidth) * size_t(rawHeight) * 3, 0.0f);
    const auto linearAt = [&](int x, int y) {
        const int cx = std::clamp(x, 0, rawWidth - 1), cy = std::clamp(y, 0, rawHeight - 1);
        const double value = (double(samples[size_t(cy) * size_t(rawWidth) + size_t(cx)]) - black) / span;
        return float(std::clamp(value, 0.0, 4.0));
    };
    for (int y = 0; y < rawHeight; ++y) {
        for (int x = 0; x < rawWidth; ++x) {
            const size_t base = (size_t(y) * size_t(rawWidth) + size_t(x)) * 3;
            const int color = cfa.at(x, y);
            if (color == 1) {
                // Green: the red and blue neighbours on either side.
                const bool redOnRow = cfa.at(x + 1, y) == 0 || cfa.at(x - 1, y) == 0;
                const float horizontal = (linearAt(x - 1, y) + linearAt(x + 1, y)) * 0.5f;
                const float vertical = (linearAt(x, y - 1) + linearAt(x, y + 1)) * 0.5f;
                rgb[base + 1] = linearAt(x, y);
                rgb[base] = redOnRow ? horizontal : vertical;
                rgb[base + 2] = redOnRow ? vertical : horizontal;
            } else if (color == 0) {
                rgb[base] = linearAt(x, y);
                rgb[base + 1] = (linearAt(x - 1, y) + linearAt(x + 1, y) + linearAt(x, y - 1) + linearAt(x, y + 1)) * 0.25f;
                rgb[base + 2] = (linearAt(x - 1, y - 1) + linearAt(x + 1, y - 1) + linearAt(x - 1, y + 1)
                                 + linearAt(x + 1, y + 1)) * 0.25f;
            } else {
                rgb[base + 2] = linearAt(x, y);
                rgb[base + 1] = (linearAt(x - 1, y) + linearAt(x + 1, y) + linearAt(x, y - 1) + linearAt(x, y + 1)) * 0.25f;
                rgb[base] = (linearAt(x - 1, y - 1) + linearAt(x + 1, y - 1) + linearAt(x - 1, y + 1)
                             + linearAt(x + 1, y + 1)) * 0.25f;
            }
        }
    }

    // What the camera read is applied at the decode (AsShotNeutral); the develop's own sliders —
    // exposure, white balance, the tone sliders and the color ones — are the measured tables' work,
    // composed and applied to the decoded picture at the end of this function.
    const double boost = std::clamp(double(settings.boost), 0.0, 1.0);

    QImage wide(QSize(rawWidth, rawHeight), QImage::Format_RGBA64_Premultiplied);
    for (int y = 0; y < rawHeight; ++y) {
        auto *line = reinterpret_cast<ushort *>(wide.scanLine(y));
        for (int x = 0; x < rawWidth; ++x) {
            const size_t base = (size_t(y) * size_t(rawWidth) + size_t(x)) * 3;
            double c[3] = { double(rgb[base]), double(rgb[base + 1]), double(rgb[base + 2]) };
            if (settings.highlightRecovery) {
                // Roll a clipped highlight down along its own hue instead of letting it go white.
                const double brightest = std::max({ c[0], c[1], c[2] });
                const double knee = 0.8;
                if (brightest > knee) {
                    const double rolled = knee + (brightest - knee) / (1.0 + (brightest - knee));
                    const double scale = rolled / brightest;
                    for (double &channel : c)
                        channel *= scale;
                }
            }
            for (double &channel : c) {
                if (boost > 0.0) {
                    const double contrasted = 0.5 + (channel - 0.5) * (1.0 + 0.35 * boost);
                    channel = channel + (contrasted - channel) * boost;
                }
                channel = std::clamp(encodeSrgb(channel), 0.0, 1.0);
            }
            line[x * 4 + 0] = ushort(std::lround(c[0] * 65535.0));
            line[x * 4 + 1] = ushort(std::lround(c[1] * 65535.0));
            line[x * 4 + 2] = ushort(std::lround(c[2] * 65535.0));
            line[x * 4 + 3] = 65535;
        }
    }

    // Noise reduction: a gentle blend toward a 3x3 average of the color, by the amount asked for.
    if (settings.noiseReduction > 0.0f) {
        const double amount = std::clamp(double(settings.noiseReduction), 0.0, 1.0) * 0.5;
        const QImage source = wide;
        for (int y = 0; y < rawHeight; ++y) {
            auto *line = reinterpret_cast<ushort *>(wide.scanLine(y));
            const auto *in = reinterpret_cast<const ushort *>(source.constScanLine(y));
            for (int x = 0; x < rawWidth; ++x) {
                for (int c = 0; c < 3; ++c) {
                    double sum = 0.0;
                    int seen = 0;
                    for (int dy = -1; dy <= 1; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            const int sx = std::clamp(x + dx, 0, rawWidth - 1);
                            const int sy = std::clamp(y + dy, 0, rawHeight - 1);
                            const auto *row = reinterpret_cast<const ushort *>(source.constScanLine(sy));
                            sum += row[sx * 4 + c];
                            ++seen;
                        }
                    }
                    const double average = seen ? sum / seen : 0.0;
                    line[x * 4 + c] = ushort(std::lround(in[x * 4 + c] + (average - in[x * 4 + c]) * amount));
                }
            }
        }
    }

    if (sixteenBit) {
        // A wide layer keeps its precision through the tables; Shadows, which reads and writes 8-bit
        // pixels, is the 8-bit develop's pass (the picture the tools and the canvas see).
        const RawTables &tables = RawTables::shared();
        if (tables.valid()) {
            const std::array<double, 6> calibration = {
                settings.calibrationRedHue, settings.calibrationRedSaturation, settings.calibrationGreenHue,
                settings.calibrationGreenSaturation, settings.calibrationBlueHue, settings.calibrationBlueSaturation
            };
            const bool measuredDividers = settings.curveShadowSplit == 25.0f && settings.curveMidtoneSplit == 50.0f
                && settings.curveHighlightSplit == 75.0f;
            const std::array<double, 4> curve = measuredDividers
                ? std::array<double, 4>{ settings.curveShadows, settings.curveDarks, settings.curveLights,
                                         settings.curveHighlights }
                : std::array<double, 4>{};
    // The Color Mixer: luminance, then saturation, then hue, eight colors each.
    std::array<double, 24> mixer{};
    for (int index = 0; index < 8; ++index) {
        mixer[size_t(index)] = settings.mixerLuminance[size_t(index)];
        mixer[size_t(8 + index)] = settings.mixerSaturation[size_t(index)];
        mixer[size_t(16 + index)] = settings.mixerHue[size_t(index)];
    }            const QVector<RawStage> stages = tables.stages(
                settings.exposure, settings.contrast, settings.highlights, settings.shadows, settings.whites,
                settings.blacks, settings.temperature, settings.tint, settings.vibrance, settings.saturation,
                RawTables::brightness(wide), calibration, curve, mixer, settings.grading);
            const QVector<float> composed = tables.compose(stages);
            if (!composed.isEmpty())
                RawTables::applyWide(wide, composed.constData());
        }
        return wide;
    }
    // The 8-bit copy: rounded with noise, the same way a 16-bit layer's copy is made. The develop's
    // sliders run on it, so Shadows (a region-adaptive pass of its own) lands where Camera Raw puts it.
    QImage eight(QSize(rawWidth, rawHeight), QImage::Format_RGBA8888_Premultiplied);
    dither_quantize16(reinterpret_cast<const uint16_t *>(wide.constBits()), eight.bits(), size_t(rawWidth),
                      size_t(rawHeight), size_t(eight.bytesPerLine()));
    return applyRawDevelop(toStraight(eight), settings);
}

} // namespace comp
