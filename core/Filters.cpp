#include "Filters.h"

#include "kernels/DitherPixels.h"
#include "Heal.h"
#include "kernels/PatchPixels.h"

#include "PixelFilters.h"
#include "kernels/AdjustPixels.h"
#include "kernels/LensPixels.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace comp {
namespace {

constexpr double kPi = 3.14159265358979323846;

struct FilterName {
    FilterKind kind;
    const char *name;
};

constexpr FilterName kFilterNames[] = {
    {FilterKind::GaussianBlur, "Gaussian Blur"},
    {FilterKind::MotionBlur, "Motion Blur"},
    {FilterKind::ProgressiveBlur, "Progressive Blur"},
    {FilterKind::AddNoise, "Add Noise"},
    {FilterKind::Vignette, "Vignette"},
    {FilterKind::BloomGlow, "Bloom / Glow"},
    {FilterKind::Dither, "Dither"},
    {FilterKind::Scanlines, "Scanlines"},
    {FilterKind::TonalContrast, "Tonal Contrast"},
    {FilterKind::LensCorrection, "Lens Correction"},
    {FilterKind::CameraRaw, "Camera Raw Filter"},
    {FilterKind::RemoveBackground, "Remove Background"},
    {FilterKind::ContentAwareFill, "Content-Aware Fill"},
    {FilterKind::Curves, "Curves"},
    {FilterKind::Exposure, "Exposure"},
    {FilterKind::GradientMap, "Gradient Map"},
    {FilterKind::Grain, "Grain"},
    {FilterKind::BlackWhite, "Black & White"},
    {FilterKind::ColorBalance, "Color Balance"},
};

double clampValue(double value, double low, double high, double fallback)
{
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

/// The adjustment a filter of the table family runs, so the two share one engine.
Adjustment adjustmentFor(const FilterKind kind, const FilterSettings &settings)
{
    Adjustment adjustment;
    switch (kind) {
    case FilterKind::Curves:
        adjustment.kind = AdjustmentKind::Curves;
        adjustment.curves = settings.curves.isEmpty() ? QVector<QVector<QPointF>>{} : settings.curves;
        if (adjustment.curves.isEmpty())
            adjustment.curves = {{{0, 0}, {255, 255}}, {{0, 0}, {255, 255}}, {{0, 0}, {255, 255}}, {{0, 0}, {255, 255}}};
        return adjustment;
    case FilterKind::Exposure:
        adjustment.kind = AdjustmentKind::Exposure;
        adjustment.exposure = settings.exposure;
        return adjustment;
    case FilterKind::GradientMap:
        adjustment.kind = AdjustmentKind::GradientMap;
        adjustment.gradientShadows = settings.gradientShadows;
        adjustment.gradientHighlights = settings.gradientHighlights;
        return adjustment;
    case FilterKind::Grain:
        adjustment.kind = AdjustmentKind::Grain;
        adjustment.grain = settings.grain;
        return adjustment;
    case FilterKind::BlackWhite:
        adjustment.kind = AdjustmentKind::BlackWhite;
        adjustment.blackWhite = settings.blackWhite;
        return adjustment;
    case FilterKind::ColorBalance:
        adjustment.kind = AdjustmentKind::ColorBalance;
        adjustment.colorBalance = settings.colorBalance;
        return adjustment;
    case FilterKind::Vignette:
    case FilterKind::GaussianBlur:
    default:
        adjustment.kind = AdjustmentKind::Invert;
        return adjustment;
    }
}

/// A rounded-rectangle vignette: the frame's distance at each pixel, shaped by Roundness, and
/// a smooth ramp from Midpoint to Feather. Described as an approximation in the porting notes.
void applyVignette(QImage &image, const FilterSettings &settings)
{
    const int width = image.width(), height = image.height();
    if (width < 2 || height < 2)
        return;
    const double amount = std::clamp(settings.vignetteAmount / 100.0, -1.0, 1.0);
    if (amount == 0)
        return;
    const double midpoint = std::clamp(settings.vignetteMidpoint / 100.0, 0.0, 1.0);
    const double feather = std::clamp(settings.vignetteFeather / 100.0, 0.001, 2.0);
    const double roundness = std::clamp(settings.vignetteRoundness / 100.0, -1.0, 1.0);
    const double exponent = 2.0 + 4.0 * (1.0 - std::max(0.0, roundness));
    const double corner = std::pow(2.0, 1.0 / exponent);
    const double protect = std::clamp(settings.vignetteHighlights / 100.0, 0.0, 1.0);
    const double red = settings.vignetteColor.red, green = settings.vignetteColor.green,
                 blue = settings.vignetteColor.blue;

    const double halfWidth = width / 2.0, halfHeight = height / 2.0;
    for (int y = 0; y < height; ++y) {
        uchar *line = image.scanLine(y);
        for (int x = 0; x < width; ++x) {
            uchar *pixel = line + x * 4;
            const int alpha = pixel[3];
            if (alpha == 0)
                continue;
            const double nx = std::abs((x + 0.5 - halfWidth) / halfWidth);
            const double ny = std::abs((y + 0.5 - halfHeight) / halfHeight);
            const double distance = std::pow(std::pow(nx, exponent) + std::pow(ny, exponent), 1.0 / exponent) / corner;
            double weight = std::clamp((distance - midpoint) / feather, 0.0, 1.0);
            weight = weight * weight * (3.0 - 2.0 * weight);
            if (weight <= 0)
                continue;
            double target[3];
            if (amount > 0) {
                target[0] = red;
                target[1] = green;
                target[2] = blue;
            } else {
                target[0] = target[1] = target[2] = 1.0; // lightening clears toward white
            }
            double effect = std::abs(amount) * weight;
            if (protect > 0) {
                const double luminance = (0.2126 * pixel[0] + 0.7152 * pixel[1] + 0.0722 * pixel[2]) / 255.0;
                effect *= 1.0 - protect * luminance;
            }
            for (int channel = 0; channel < 3; ++channel) {
                const double from = pixel[channel] / 255.0;
                const double value = from + (target[channel] - from) * effect;
                pixel[channel] = uchar(std::clamp(value * 255.0 + 0.5, 0.0, 255.0));
            }
        }
    }
}

/// Bloom: the highlights, blurred, screened back over the picture at `bloomAmount`%.
void applyBloom(QImage &image, const FilterSettings &settings)
{
    const double amount = std::clamp(settings.bloomAmount / 100.0, 0.0, 1.0);
    if (amount <= 0)
        return;
    const QImage original = image;
    QImage highlights = image;
    const double threshold = 0.55;
    for (int y = 0; y < highlights.height(); ++y) {
        uchar *line = highlights.scanLine(y);
        for (int x = 0; x < highlights.width(); ++x) {
            uchar *pixel = line + x * 4;
            if (pixel[3] == 0)
                continue;
            const double luminance = (0.3 * pixel[0] + 0.59 * pixel[1] + 0.11 * pixel[2]) / 255.0;
            const double weight = std::clamp((luminance - threshold) / (1.0 - threshold), 0.0, 1.0);
            for (int channel = 0; channel < 3; ++channel)
                pixel[channel] = uchar(std::clamp(pixel[channel] * weight + 0.5, 0.0, 255.0));
        }
    }
    gaussianBlur(highlights, std::clamp(settings.bloomRadius, 1.0, 150.0));
    for (int y = 0; y < image.height(); ++y) {
        uchar *line = image.scanLine(y);
        const uchar *glow = highlights.constScanLine(y);
        const uchar *source = original.constScanLine(y);
        for (int x = 0; x < image.width(); ++x) {
            uchar *pixel = line + x * 4;
            for (int channel = 0; channel < 3; ++channel) {
                const double added = glow[x * 4 + channel] * amount;
                const double mixed = source[x * 4 + channel] + added * (1.0 - source[x * 4 + channel] / 255.0);
                pixel[channel] = uchar(std::clamp(mixed + 0.5, 0.0, 255.0));
            }
            // The glow spreads past the pixels that made it: its coverage lifts the alpha where the
            // picture was transparent, instead of being hidden behind it. Where the picture is
            // already opaque the alpha stays as it was.
            const double coverage = glow[x * 4 + 3] / 255.0 * amount;
            const double sourceAlpha = source[x * 4 + 3] / 255.0;
            pixel[3] = uchar(std::clamp(std::max(sourceAlpha, coverage) * 255.0 + 0.5, 0.0, 255.0));
        }
    }
}

} // namespace

QString filterKindName(FilterKind kind)
{
    for (const FilterName &entry : kFilterNames) {
        if (entry.kind == kind)
            return QString::fromLatin1(entry.name);
    }
    return QStringLiteral("Gaussian Blur");
}

std::optional<FilterKind> filterKindFromName(QStringView name)
{
    for (const FilterName &entry : kFilterNames) {
        if (name == QLatin1StringView(entry.name))
            return entry.kind;
    }
    return std::nullopt;
}

FilterSettings FilterSettings::normalised() const
{
    FilterSettings result = *this;
    result.radius = clampValue(radius, 0.1, 250, 5);
    result.angle = clampValue(angle, -90, 90, 0);
    result.distance = clampValue(distance, 1, 2000, 10);
    result.amount = clampValue(amount, 0.1, 400, 10);
    result.bloomAmount = clampValue(bloomAmount, 0, 100, 40);
    result.bloomRadius = clampValue(bloomRadius, 1, 150, 24);
    result.vignetteAmount = clampValue(vignetteAmount, -100, 100, 35);
    result.vignetteMidpoint = clampValue(vignetteMidpoint, 0, 100, 50);
    result.vignetteRoundness = clampValue(vignetteRoundness, -100, 100, 100);
    result.vignetteFeather = clampValue(vignetteFeather, 0, 100, 60);
    result.vignetteHighlights = clampValue(vignetteHighlights, 0, 100, 25);
    result.distortion = clampValue(distortion, -100, 100, 0);
    result.scanSpacing = int(clampValue(scanSpacing, 2, 32, 4));
    result.scanThickness = clampValue(scanThickness, 5, 100, 70);
    result.scanGlow = clampValue(scanGlow, 0, 100, 0);
    result.scanDots = clampValue(scanDots, 0, 100, 0);
    result.scanWobble = clampValue(scanWobble, 0, 64, 0);
    result.scanDisplace = clampValue(scanDisplace, -100, 100, 0);
    result.scanSmoothness = clampValue(scanSmoothness, 0, 100, 50);
    result.scanThreshold = clampValue(scanThreshold, 0, 100, 0);
    result.scanSplit = clampValue(scanSplit, 0, 16, 0);
    result.scanDensity = clampValue(scanDensity, -100, 100, 0);
    result.scanContrast = clampValue(scanContrast, -100, 100, 0);
    result.scanBlackLevel = clampValue(scanBlackLevel, 0, 100, 0);
    result.progressiveFrom = clampValue(progressiveFrom, 0, 250, 0);
    result.progressiveTo = clampValue(progressiveTo, 0, 250, 40);
    result.tonalAmount = clampValue(tonalAmount, 0, 100, 50);
    result.tonalShadows = clampValue(tonalShadows, -100, 100, 0);
    result.tonalMidtones = clampValue(tonalMidtones, -100, 100, 25);
    result.tonalHighlights = clampValue(tonalHighlights, -100, 100, 0);
    result.tonalRadius = clampValue(tonalRadius, 1, 250, 30);
    result.ditherStyle = int(clampValue(ditherStyle, 0, 9, 1));
    result.ditherLevels = int(clampValue(ditherLevels, 2, 8, 2));
    result.ditherDiffusion = clampValue(ditherDiffusion, 0, 100, 100);
    result.ditherDensity = clampValue(ditherDensity, -100, 100, 0);
    result.ditherContrast = clampValue(ditherContrast, -100, 100, 0);
    result.ditherCell = int(clampValue(ditherCell, 2, 64, 6));
    result.ditherAngle = clampValue(ditherAngle, -180, 180, 0);
    return result;
}

bool canApplyFilter(FilterKind kind, QString *reason)
{
    switch (kind) {
    case FilterKind::RemoveBackground:
        if (reason) {
            *reason = QStringLiteral("“%1” needs Apple Vision, which this build does not have.")
                          .arg(filterKindName(kind));
        }
        return false;
    default:
        return true;
    }
}

bool applyFilter(FilterKind kind, QImage &image, const FilterSettings &rawSettings, QString *reason)
{
    if (image.format() == QImage::Format_ARGB32_Premultiplied)
        image = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (image.format() != QImage::Format_RGBA8888_Premultiplied) {
        if (reason)
            *reason = QStringLiteral("This layer's pixels are not in a format a filter can read.");
        return false;
    }
    if (!canApplyFilter(kind, reason))
        return false;
    const FilterSettings settings = rawSettings.normalised();
    const size_t count = size_t(image.width()) * size_t(image.height());

    // The kinds that run through the adjustment engine.
    switch (kind) {
    case FilterKind::Curves:
    case FilterKind::Exposure:
    case FilterKind::GradientMap:
    case FilterKind::Grain:
    case FilterKind::BlackWhite:
    case FilterKind::ColorBalance: {
        const Adjustment adjustment = adjustmentFor(kind, settings);
        return applyAdjustment(adjustment, image, AdjustmentContext{});
    }
    case FilterKind::GaussianBlur: {
        const QImage alpha = settings.preserveTransparency ? image : QImage();
        gaussianBlur(image, settings.radius);
        if (settings.preserveTransparency) {
            // Keep each pixel's own transparency: only the colors blurred.
            for (int y = 0; y < image.height(); ++y) {
                uchar *line = image.scanLine(y);
                const uchar *kept = alpha.constScanLine(y);
                for (int x = 0; x < image.width(); ++x) {
                    line[x * 4 + 3] = kept[x * 4 + 3];
                    for (int channel = 0; channel < 3; ++channel)
                        line[x * 4 + channel] = uchar(std::min<int>(line[x * 4 + channel], kept[x * 4 + 3]));
                }
            }
        }
        return true;
    }
    case FilterKind::MotionBlur:
        motionBlur(image, settings.angle, settings.distance);
        return true;
    case FilterKind::AddNoise:
        addNoise(image, settings.amount, settings.gaussian, settings.monochromatic, settings.seed);
        return true;
    case FilterKind::Vignette:
        applyVignette(image, settings);
        return true;
    case FilterKind::BloomGlow:
        applyBloom(image, settings);
        return true;
    case FilterKind::LensCorrection: {
        if (settings.distortion == 0)
            return true;
        QImage source = image;
        lens_distort(source.constBits(), image.bits(), size_t(image.width()), size_t(image.height()),
                     size_t(image.bytesPerLine()), (settings.distortion / 100.0) * 0.35);
        Q_UNUSED(count);
        return true;
    }
    case FilterKind::CameraRaw: {
        // The same develop engine the sheet drives, applied to the layer's pixels: the settings come
        // in as the sheet left them, and at their as-shot values they leave the picture alone.
        if (settings.develop.isAsShot())
            return true;
        // The develop returns straight pixels; the filters above this one work premultiplied.
        image = applyRawDevelop(image, settings.develop).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        return true;
    }
    case FilterKind::Scanlines: {
        ScanlinesParams params{};
        params.spacing = settings.scanSpacing;
        params.thickness = float(settings.scanThickness / 100);
        params.dots = float(settings.scanDots / 100);
        params.wobble = float(settings.scanWobble);
        params.displace = float(settings.scanDisplace);
        params.threshold = float(settings.scanThreshold / 100);
        params.split = float(settings.scanSplit);
        params.density = float(settings.scanDensity / 100);
        params.contrast = float(settings.scanContrast / 100);
        params.blackLevel = float(settings.scanBlackLevel / 100);
        params.smoothness = float(settings.scanSmoothness / 100);
        params.originalColors = 0;
        params.dark[0] = params.dark[1] = params.dark[2] = 0;
        params.light[0] = params.light[1] = params.light[2] = 255;
        const int applied = scanlines_apply(image.bits(), size_t(image.width()), size_t(image.height()),
                                            size_t(image.bytesPerLine()), &params);
        if (applied == 0) {
            if (reason)
                *reason = QStringLiteral("The scanlines ran out of memory.");
            return false;
        }
        // The glow is the lines' own light, blurred and added back over them.
        if (settings.scanGlow > 0) {
            QImage bloom = image;
            gaussianBlur(bloom, settings.scanSpacing * 3 + 3);
            dither_glow(image.bits(), bloom.constBits(), size_t(image.width()), size_t(image.height()),
                        size_t(image.bytesPerLine()), float(settings.scanGlow / 100 * 2.5));
        }
        return true;
    }
    case FilterKind::ProgressiveBlur: {
        // A few blurs at growing radii, and every pixel picks between the two nearest by how far
        // along the line (or out from the point) it sits.
        const double from = settings.progressiveInverted ? settings.progressiveTo : settings.progressiveFrom;
        const double to = settings.progressiveInverted ? settings.progressiveFrom : settings.progressiveTo;
        const double strongest = std::max(from, to);
        if (strongest <= 0.5)
            return true;

        const QPointF start = settings.progressiveHasLine ? settings.progressiveStart
                                                          : QPointF(image.width() * 0.5, 0);
        const QPointF end = settings.progressiveHasLine ? settings.progressiveEnd
                                                        : QPointF(image.width() * 0.5, image.height());
        const QPointF span = end - start;
        const double length2 = span.x() * span.x() + span.y() * span.y();
        const double length = std::sqrt(length2);

        constexpr int steps = 8;
        std::vector<QImage> levels;
        levels.reserve(steps + 1);
        for (int step = 0; step <= steps; ++step) {
            QImage level = image;
            const double radius = strongest * step / steps;
            if (radius > 0.3)
                gaussianBlur(level, radius / 3.0); // a radius is about three sigmas
            levels.push_back(level);
        }

        for (int y = 0; y < image.height(); ++y) {
            uchar *line = image.scanLine(y);
            for (int x = 0; x < image.width(); ++x) {
                double t = 0;
                if (settings.progressiveRadial) {
                    const double dx = x - start.x(), dy = y - start.y();
                    t = length > 0 ? std::hypot(dx, dy) / length : 0;
                } else if (length2 > 0) {
                    t = ((x - start.x()) * span.x() + (y - start.y()) * span.y()) / length2;
                }
                t = std::clamp(t, 0.0, 1.0);
                const double radius = from + (to - from) * t;
                const double position = std::clamp(radius / strongest, 0.0, 1.0) * steps;
                const int low = int(std::floor(position));
                const int high = std::min(steps, low + 1);
                const double blend = position - low;
                const uchar *near = levels[size_t(low)].constScanLine(y) + x * 4;
                const uchar *far = levels[size_t(high)].constScanLine(y) + x * 4;
                for (int channel = 0; channel < 4; ++channel)
                    line[x * 4 + channel] =
                        uchar(std::lround(near[channel] + (far[channel] - near[channel]) * blend));
            }
        }
        return true;
    }
    case FilterKind::ContentAwareFill: {
        // The hole is either given outright (a selection being rebuilt) or taken as what the layer
        // does not paint; either way the fill copies the picture around it in.
        std::vector<uint8_t> hole(size_t(image.width()) * size_t(image.height()), 0);
        size_t holes = 0;
        if (settings.holeMask && settings.holeMask->size() == image.size()) {
            const QImage mask = settings.holeMask->format() == QImage::Format_Grayscale8
                ? *settings.holeMask
                : settings.holeMask->convertToFormat(QImage::Format_Grayscale8);
            for (int y = 0; y < image.height(); ++y) {
                const uchar *line = mask.constScanLine(y);
                for (int x = 0; x < image.width(); ++x) {
                    if (line[x] >= 128) {
                        hole[size_t(y) * size_t(image.width()) + size_t(x)] = 255;
                        ++holes;
                    }
                }
            }
        } else {
            for (int y = 0; y < image.height(); ++y) {
                const uchar *line = image.constScanLine(y);
                for (int x = 0; x < image.width(); ++x) {
                    if (line[x * 4 + 3] < 128) {
                        hole[size_t(y) * size_t(image.width()) + size_t(x)] = 255;
                        ++holes;
                    }
                }
            }
        }
        if (holes == 0) {
            if (reason)
                *reason = settings.holeMask
                    ? QStringLiteral("Nothing inside the selection is being filled.")
                    : QStringLiteral("This layer has no transparent area to fill.");
            return false;
        }
        if (patch_fill(image.bits(), size_t(image.bytesPerLine()), hole.data(), size_t(image.width()),
                       image.width(), image.height(), settings.seed) != 1) {
            if (reason)
                *reason = QStringLiteral("The fill needs opaque pixels around the hole to copy from.");
            return false;
        }
        return true;
    }    case FilterKind::TonalContrast: {
        // Detail is measured against a blurred copy, as Photoshop does, then boosted per band.
        QImage blurred = image;
        gaussianBlur(blurred, settings.tonalRadius);
        adjust_tonal_contrast(image.bits(), blurred.constBits(), size_t(image.width()), size_t(image.height()),
                              size_t(image.bytesPerLine()), size_t(blurred.bytesPerLine()), settings.tonalAmount,
                              settings.tonalShadows, settings.tonalMidtones, settings.tonalHighlights);
        rgba_clamp_premultiplied(image.bits(), count);
        return true;
    }
    case FilterKind::Dither: {
        // Glyph styles need a glyph set, which this build does not ship.
        if (settings.ditherStyle == 9) {
            if (reason)
                *reason = QStringLiteral("The glyph dither needs a glyph set; the other styles do not.");
            return false;
        }
        DitherParams params{};
        params.style = settings.ditherStyle;
        params.levels = settings.ditherLevels;
        params.diffusion = float(settings.ditherDiffusion / 100);
        params.density = float(settings.ditherDensity / 100);
        params.contrast = float(settings.ditherContrast / 100);
        params.cell = settings.ditherCell;
        params.angle = float(settings.ditherAngle * M_PI / 180.0);
        params.lightOnDark = settings.ditherLightOnDark ? 1 : 0;
        params.originalColors = settings.ditherOriginalColors ? 1 : 0;
        params.dark[0] = params.dark[1] = params.dark[2] = 0;
        params.light[0] = params.light[1] = params.light[2] = 255;
        params.glyphWidth = 0;
        params.glyphHeight = 0;
        params.glyphs = nullptr;
        params.glyphCoverage = nullptr;
        params.glyphCount = 0;
        if (dither_apply(image.bits(), size_t(image.width()), size_t(image.height()),
                         size_t(image.bytesPerLine()), &params) == 0) {
            if (reason)
                *reason = QStringLiteral("The dither ran out of memory.");
            return false;
        }
        return true;
    }
    default:
        if (reason)
            *reason = QStringLiteral("“%1” is not implemented yet.").arg(filterKindName(kind));
        return false;
    }
}

} // namespace comp
