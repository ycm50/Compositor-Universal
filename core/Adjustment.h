#pragma once
//
// Adjustment layers: a layer with no pixels that changes what has been composited below it.
//
// The settings are the original's, read from the same manifest keys, and where the original
// had a C kernel (Gradient Map, Black & White, Color Balance, Grain, Levels) this build runs
// that same kernel, so the numbers match rather than resemble.

#include "Types.h"

#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QPointF>
#include <QVector>

#include <optional>

namespace comp {

enum class AdjustmentKind {
    HueSaturation,
    Levels,
    Curves,
    Exposure,
    GradientMap,
    Grain,
    Invert,
    BlackWhite,
    ColorBalance,
    GaussianBlur,
    MotionBlur,
    AddNoise,
};

QString adjustmentKindName(AdjustmentKind kind);
std::optional<AdjustmentKind> adjustmentKindFromName(QStringView name);

struct LevelRange {
    double black = 0;
    double gamma = 1;
    double white = 255;
    double outputBlack = 0;
    double outputWhite = 255;

    LevelRange normalised() const;
    /// One channel's output for an input in 0…1, as the original computes it.
    double apply(double value) const;
    /// The same mapping with the input left unclamped at the white point: an HDR layer's highlights
    /// are dimmed in proportion rather than all landing on the output white.
    double appliedToHdr(double value) const;
};

struct RangeAdjustment {
    double hue = 0;
    double saturation = 0;
    double lightness = 0;
    bool operator==(const RangeAdjustment &) const = default;
};

/// A hue band in degrees, wrapping at 360: full strength between rangeStart and rangeEnd,
/// fading to nothing at falloffStart and falloffEnd.
struct HueBand {
    double falloffStart = 0;
    double rangeStart = 0;
    double rangeEnd = 360;
    double falloffEnd = 360;

    static HueBand defaultFor(const QString &colorRange);
    double weight(double hue) const;
};

struct AdjustmentColor {
    double red = 0;
    double green = 0;
    double blue = 0;
};

struct ExposureSettings {
    double exposure = 0;
    double offset = 0;
    double gamma = 1;
    ExposureSettings normalised() const;
    /// Each channel's output (0…1) for each input byte.
    QVector<float> table() const;
};

struct GrainSettings {
    double amount = 25;
    double size = 1.5;
    double roughness = 50;
    uint32_t seed = 0;
};

struct BlackWhiteSettings {
    double reds = 40;
    double yellows = 60;
    double greens = 40;
    double cyans = 60;
    double blues = 20;
    double magentas = 80;
    bool tint = false;
    double tintHue = 40;
    double tintSaturation = 20;
};

struct ColorBalanceSettings {
    double shadowCyanRed = 0;
    double shadowMagentaGreen = 0;
    double shadowYellowBlue = 0;
    double midCyanRed = 0;
    double midMagentaGreen = 0;
    double midYellowBlue = 0;
    double highlightCyanRed = 0;
    double highlightMagentaGreen = 0;
    double highlightYellowBlue = 0;
    bool preserveLuminosity = true;
    bool isIdentity() const;
};

struct Adjustment {
    AdjustmentKind kind = AdjustmentKind::Invert;

    /// Hue/Saturation. With `hsvSettings` absent the flattened trio below is what applies,
    /// exactly as the original falls back to it.
    bool hasHSVSettings = false;
    QString hsvRange = QStringLiteral("Master");
    bool colorize = false;
    bool invertRange = false;
    QHash<QString, RangeAdjustment> hsvAdjustments;
    QHash<QString, HueBand> hsvBands;
    double hue = 0;
    double saturation = 0;
    double lightness = 0;

    QVector<LevelRange> levelsRanges = QVector<LevelRange>(4);
    QVector<QVector<QPointF>> curves;

    ExposureSettings exposure;
    AdjustmentColor gradientShadows{0, 0, 0};
    AdjustmentColor gradientHighlights{1, 1, 1};
    bool gradientReversed = false;
    GrainSettings grain;
    BlackWhiteSettings blackWhite;
    ColorBalanceSettings colorBalance;

    double blurRadius = 10;
    double motionAngle = 0;
    double motionDistance = 10;
    double noiseAmount = 10;
    bool noiseGaussian = false;
    bool noiseMonochromatic = false;
    uint32_t noiseSeed = 0;

    /// Keys this build does not read, carried through untouched.
    QJsonObject raw;

    bool isValid() const;
};

std::optional<Adjustment> adjustmentFromJson(const QJsonObject &json);
QJsonObject adjustmentToJson(const Adjustment &adjustment);

/// One channel's curve at a value in 0…1, with the RGB curve applied over it: the same mapping the
/// 256-entry table holds, asked for a value directly, which is what a 16-bit layer needs.
double curveValueAt(const Adjustment &adjustment, int channel, double value);

/// Hue/Saturation's color cube: `kHueSaturationCubeDimension` cubed RGB triples, in the same order the
/// 8-bit tables use, so a 16-bit layer can be taken through the very same cube.
inline constexpr int kHueSaturationCubeDimension = 33;
QVector<float> hueSaturationCube(const Adjustment &adjustment);

/// Where the surface being adjusted sits in the document, so grain stays put.
struct AdjustmentContext {
    QPointF documentOrigin{0, 0};
    double unitsPerPixel = 1;
};

/// True when this build can apply the kind today. Adjustment layers of the other kinds are
/// counted as undrawn rather than silently ignored.
bool canApply(AdjustmentKind kind);

/// True when `adjustment`'s settings leave every pixel as it was: the identity for its kind.
/// Deliberately conservative — a kind whose identity cannot be proven answers false, and the
/// caller takes the ordinary path. A wrong `true` would silently drop an adjustment, so anything
/// the kernel clamps into still doing work (a blur radius, a noise amount) is not the identity.
bool isIdentity(const Adjustment &adjustment);

/// Applies `adjustment` in place to a premultiplied RGBA8888 surface (the byte order the
/// kernels expect). Returns false when the kind is not implemented yet.
bool applyAdjustment(const Adjustment &adjustment, QImage &premultiplied, const AdjustmentContext &context);

} // namespace comp
