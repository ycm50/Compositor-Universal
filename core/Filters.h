#pragma once
//
// Filters: one destructive pass over a layer's pixels, as Photoshop's Filter menu does it.
//
// The kinds that change each color on its own (Curves, Exposure, Gradient Map, Grain, Black &
// White, Color Balance, Levels, Hue/Saturation, Invert) run through the same engine as the
// adjustment layers, so a filter and its adjustment twin cannot drift apart. The rest —
// blurs, noise, vignette, bloom, lens correction — are the neighborhood passes in
// `PixelFilters.h` and this file.

#include "Adjustment.h"
#include "Raw.h"
#include "Types.h"

#include <QImage>
#include <QPointF>
#include <QString>

#include <optional>

namespace comp {

/// The original's FilterKind, in its order and with its saved spellings.
enum class FilterKind {
    GaussianBlur,
    MotionBlur,
    ProgressiveBlur,
    AddNoise,
    Vignette,
    BloomGlow,
    Dither,
    Scanlines,
    TonalContrast,
    LensCorrection,
    CameraRaw,
    RemoveBackground,
    ContentAwareFill,
    Curves,
    Exposure,
    GradientMap,
    Grain,
    BlackWhite,
    ColorBalance,
};

inline constexpr int kFilterKindCount = 19;

QString filterKindName(FilterKind kind);
std::optional<FilterKind> filterKindFromName(QStringView name);

struct FilterSettings {
    double radius = 5;          // Gaussian blur, in pixels
    bool preserveTransparency = false;
    double angle = 0;           // Motion blur direction, degrees
    double distance = 10;       // Motion blur streak, pixels
    double amount = 10;         // Add Noise percentage
    bool gaussian = false;
    bool monochromatic = false;
    double bloomAmount = 40;
    double bloomRadius = 24;
    double vignetteAmount = 35;
    AdjustmentColor vignetteColor{0, 0, 0};
    double vignetteMidpoint = 50;
    double vignetteRoundness = 100;
    double vignetteFeather = 60;
    double vignetteHighlights = 25;
    double distortion = 0;      // Lens Correction, −100…100
    /// The develop settings the Camera Raw filter applies, as the develop sheet made them.
    RawDevelopSettings develop;
    quint32 seed = 0;
    /// Content-Aware Fill: what to rebuild. When null the layer transparent areas are filled
    /// instead, which is the older behaviour. The mask is the size of the image, 255 at a hole.
    const QImage *holeMask = nullptr;

    // Settings for the kinds that share the adjustment engine.
    QVector<LevelRange> levelsRanges = QVector<LevelRange>(4);
    QVector<QVector<QPointF>> curves;
    ExposureSettings exposure;
    AdjustmentColor gradientShadows{0, 0, 0};
    AdjustmentColor gradientHighlights{1, 1, 1};
    GrainSettings grain;
    BlackWhiteSettings blackWhite;
    ColorBalanceSettings colorBalance;
    double hue = 0, saturation = 0, lightness = 0;
    bool colorize = false;

    // Filter › Progressive Blur: the blur grows along a line, or out from a point.
    double progressiveFrom = 0;      // blur radius at the start
    double progressiveTo = 40;       // blur radius at the end
    bool progressiveRadial = false;  // radial instead of linear
    bool progressiveInverted = false;
    bool progressiveHasLine = false; // false: start at the middle top edge, end at the middle bottom
    QPointF progressiveStart;
    QPointF progressiveEnd;

    // Filter › Scanlines: the picture as a CRT draws it.
    int scanSpacing = 4;        // pixels between lines
    double scanThickness = 70;  // 5–100: how much of the gap a bright line fills
    double scanGlow = 0;        // 0–100
    double scanDots = 0;        // 0–100
    double scanWobble = 0;      // pixels
    double scanDisplace = 0;    // pixels, −100…100
    double scanSmoothness = 50; // 0–100
    double scanThreshold = 0;   // 0–100
    double scanSplit = 0;       // pixels
    double scanDensity = 0;     // −100…100
    double scanContrast = 0;    // −100…100
    double scanBlackLevel = 0;  // 0–100

    // Filter › Tonal Contrast: detail at `tonalAmount` percent, split across the three bands.
    double tonalAmount = 50;
    double tonalShadows = 0;
    double tonalMidtones = 25;
    double tonalHighlights = 0;
    double tonalRadius = 30; // blur radius the contrast is measured against

    // Filter › Dither: the picture in a limited palette.
    int ditherStyle = 1;      // 1: Floyd–Steinberg, see DitherStyle
    int ditherLevels = 2;     // tones per channel, 2–8
    double ditherDiffusion = 100; // 0–100: how much error passes on
    double ditherDensity = 0;     // −100…100
    double ditherContrast = 0;    // −100…100
    int ditherCell = 6;           // halftone cell, pixels
    double ditherAngle = 0;       // degrees
    bool ditherLightOnDark = false;
    bool ditherOriginalColors = true;

    FilterSettings normalised() const;
};

/// True when this build can run the kind. The ones it cannot say so through `reason` instead
/// of quietly doing nothing.
bool canApplyFilter(FilterKind kind, QString *reason = nullptr);

/// Runs the filter in place on premultiplied RGBA8888 pixels.
bool applyFilter(FilterKind kind, QImage &premultiplied, const FilterSettings &settings, QString *reason = nullptr);

} // namespace comp
