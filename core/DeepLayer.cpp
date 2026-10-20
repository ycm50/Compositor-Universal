#include "DeepLayer.h"

#include "PixelFilters.h"
#include "Surface.h"
#include "kernels/DeepPixels.h"
#include "kernels/DitherPixels.h"

#include <QImage>
#include <QPainter>


namespace comp {

bool isDeepImage(const QImage &image)
{
    return image.format() == QImage::Format_RGBA64_Premultiplied;
}

QImage canonicalDeep(const QImage &image)
{
    if (image.isNull())
        return image;
    if (image.format() == QImage::Format_RGBA64_Premultiplied)
        return image;
    return image.convertToFormat(QImage::Format_RGBA64_Premultiplied);
}

QImage ditheredFromDeep(const QImage &deep)
{
    if (deep.isNull())
        return deep;
    const QImage wide = canonicalDeep(deep);
    // The kernel rounds 16-bit premultiplied pixels into 8-bit ones, one row at a time.
    QImage eight(wide.size(), QImage::Format_RGBA8888_Premultiplied);
    dither_quantize16(reinterpret_cast<const uint16_t *>(wide.constBits()),
                      eight.bits(), size_t(wide.width()), size_t(wide.height()),
                      size_t(eight.bytesPerLine()));
    // The document keeps straight alpha, so hand back what the rest of the app uses.
    return toStraight(eight);
}

bool isHdrImage(const QImage &image)
{
    return image.format() == QImage::Format_RGBA16FPx4_Premultiplied;
}

QImage canonicalHdr(const QImage &image)
{
    if (image.isNull())
        return image;
    if (image.format() == QImage::Format_RGBA16FPx4_Premultiplied)
        return image;
    return image.convertToFormat(QImage::Format_RGBA16FPx4_Premultiplied);
}

float hdrPeak(const QImage &hdr)
{
    if (hdr.isNull())
        return 1.0f;
    const QImage wide = canonicalHdr(hdr);
    const float peak = deep_half_peak(reinterpret_cast<const uint16_t *>(wide.constBits()),
                                      size_t(wide.bytesPerLine()), size_t(wide.width()), size_t(wide.height()));
    return peak > 1.0f ? peak : 1.0f;
}

void applyHdrExposure(QImage &hdr, float scale, float offset, float inverseGamma)
{
    if (hdr.isNull())
        return;
    if (hdr.format() != QImage::Format_RGBA16FPx4_Premultiplied)
        hdr = canonicalHdr(hdr);
    deep_hdr_exposure(reinterpret_cast<uint16_t *>(hdr.bits()), size_t(hdr.bytesPerLine()),
                      size_t(hdr.width()), size_t(hdr.height()), scale, offset, inverseGamma);
}

bool applyHdrExposure(QImage &hdr, const ExposureSettings &settings)
{
    if (hdr.isNull())
        return false;
    // The dialog works in stops, an offset and a gamma; the kernel wants the scale they come to and
    // the power to finish with, which is exactly what the 8-bit table does (16-bit and HDR alike).
    const ExposureSettings normalised = settings.normalised();
    const float scale = float(std::pow(2.0, normalised.exposure));
    applyHdrExposure(hdr, scale, float(normalised.offset), float(1.0 / normalised.gamma));
    return true;
}

QImage hdrThroughOperation(const QImage &hdr, const std::function<QImage(const QImage &)> &operation)
{
    const QImage source = canonicalHdr(hdr);
    const int width = source.width();
    const int height = source.height();
    if (width <= 0 || height <= 0)
        return QImage();

    // Inside white, with the scale each pixel was brought down by kept beside it.
    QImage normal(width, height, QImage::Format_RGBA64_Premultiplied);
    QVector<float> scales(size_t(width) * size_t(height), 1.0f);
    deep_hdr_normalize(reinterpret_cast<const uint16_t *>(source.constBits()), size_t(source.bytesPerLine()),
                       reinterpret_cast<uint16_t *>(normal.bits()), size_t(normal.bytesPerLine()),
                       scales.data(), size_t(width), size_t(height));

    // The operation itself runs at the precision the tools work at.
    const QImage eight = normal.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    QImage operated = operation(eight);
    if (operated.isNull() || operated.size() != source.size())
        return QImage();
    const QImage wide = canonicalDeep(operated);

    // And the scales go back on: what was past white is past white again.
    QImage result(width, height, QImage::Format_RGBA16FPx4_Premultiplied);
    if (result.isNull())
        return QImage();
    deep_hdr_restore(reinterpret_cast<const uint16_t *>(wide.constBits()), size_t(wide.bytesPerLine()),
                     scales.data(), reinterpret_cast<uint16_t *>(result.bits()),
                     size_t(result.bytesPerLine()), size_t(width), size_t(height));
    return result;
}

bool applyAdjustmentToHdr(const Adjustment &adjustment, QImage &hdr, const AdjustmentContext &context)
{
    if (hdr.isNull())
        return false;
    // Exposure and Levels work on the whole range exactly, so they are used as they are; anything
    // else is taken through the normalized route, which is how it keeps the highlights.
    if (adjustment.kind == AdjustmentKind::Exposure) {
        QImage wide = canonicalHdr(hdr);
        const bool applied = applyHdrExposure(wide, adjustment.exposure);
        if (applied)
            hdr = wide;
        return applied;
    }
    if (adjustment.kind == AdjustmentKind::Levels) {
        QImage wide = canonicalHdr(hdr);
        const bool applied = applyHdrLevels(wide, adjustment);
        if (applied)
            hdr = wide;
        return applied;
    }
    const QImage result = hdrThroughOperation(hdr, [&adjustment, &context](const QImage &eight) {
        QImage operated = eight.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        applyAdjustment(adjustment, operated, context);
        return operated;
    });
    if (result.isNull())
        return false;
    hdr = result;
    return true;
}
QImage renderForHdrExport(const Project &project, QStringList *notes)
{
    const int width = project.manifest.width;
    const int height = project.manifest.height;
    if (width <= 0 || height <= 0)
        return QImage();
    QImage canvas(width, height, QImage::Format_RGBA16FPx4_Premultiplied);
    canvas.fill(Qt::transparent);
    const auto note = [notes](const QString &message) {
        if (notes && !notes->contains(message))
            notes->append(message);
    };

    // Bottom to top, the order the manifest draws in, with folders left out.
    const OrderResult order = resolveOrder(project.manifest);
    const auto index = layerIndex(project.manifest);
    for (const QUuid &id : order.drawn) {
        const int at = index.value(id, -1);
        if (at < 0)
            continue;
        const LayerRecord &layer = project.manifest.layers.at(at);

        // An adjustment layer has no pixels: it changes what is under it. The ones that work on the
        // full range are applied to the float canvas; the rest go through the normalized route,
        // which keeps what is past white rather than clipping it.
        const QJsonValue adjustmentValue = layer.passthrough.value(QStringLiteral("adjustment"));
        if (adjustmentValue.isObject()) {
            const std::optional<Adjustment> parsed = adjustmentFromJson(adjustmentValue.toObject());
            if (!parsed) {
                note(QStringLiteral("An adjustment layer could not be read and was left out of the HDR export."));
                continue;
            }
            // Exposure and Levels have exact full-range forms; everything else goes through the
            // normalized route, which keeps what is past white rather than clipping it.
            AdjustmentContext context;
            context.documentOrigin = QPointF(0, 0);
            applyAdjustmentToHdr(*parsed, canvas, context);
            continue;
        }

        // A layer's pixels are its half floats when it has them, and its 8-bit copy when it does not.
        QImage source;
        if (const auto wide = project.hdr.constFind(id); wide != project.hdr.constEnd() && !wide->isNull()) {
            source = canonicalHdr(*wide);
        } else {
            const QImage eight = project.images.value(id);
            if (eight.isNull())
                continue;
            source = canonicalHdr(eight);
        }
        if (layer.blendMode != BlendMode::Normal) {
            note(QStringLiteral("A layer with a blend mode other than normal is composited normally in the "
                                "HDR export."));
        }
        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, layer.transform.sampling != Sampling::Nearest);
        painter.setOpacity(std::clamp(layer.opacity, 0.0, 1.0));
        painter.setTransform(layer.transform.localToDocument());
        painter.drawImage(QRectF(0, 0, layer.transform.size.width(), layer.transform.size.height()), source);
    }
    return canvas;
}
namespace {

/// Walks a 16-bit premultiplied image and replaces each straight channel with `map(value)`, where the
/// value is 0…1 straight and the result is 0…1 straight as well.
void mapDeepPixels(QImage &deep, const std::function<double(double)> &map)
{
    for (int y = 0; y < deep.height(); ++y) {
        auto *line = reinterpret_cast<quint16 *>(deep.scanLine(y));
        for (int x = 0; x < deep.width(); ++x) {
            quint16 *pixel = line + x * 4;
            const double alpha = pixel[3] / 65535.0;
            if (alpha <= 0.0)
                continue;
            for (int c = 0; c < 3; ++c) {
                const double straight = pixel[c] / 65535.0 / alpha;
                const double out = std::clamp(map(straight), 0.0, 1.0) * alpha;
                pixel[c] = quint16(std::clamp(out * 65535.0 + 0.5, 0.0, 65535.0));
            }
        }
    }
}

} // namespace

bool applyDeepLevels(QImage &deep, const Adjustment &adjustment)
{
    if (deep.isNull() || adjustment.levelsRanges.size() < 4)
        return false;
    QImage wide = canonicalDeep(deep);
    const LevelRange rgb = adjustment.levelsRanges[0].normalised();
    const LevelRange channels[3] = { adjustment.levelsRanges[1].normalised(),
                                     adjustment.levelsRanges[2].normalised(),
                                     adjustment.levelsRanges[3].normalised() };
    // The same two ranges the table composes, but asked for the value in front of it: no 256 steps.
    for (int y = 0; y < wide.height(); ++y) {
        auto *line = reinterpret_cast<quint16 *>(wide.scanLine(y));
        for (int x = 0; x < wide.width(); ++x) {
            quint16 *pixel = line + x * 4;
            const double alpha = pixel[3] / 65535.0;
            if (alpha <= 0.0)
                continue;
            for (int c = 0; c < 3; ++c) {
                const double straight = pixel[c] / 65535.0 / alpha;
                const double out = rgb.apply(channels[c].apply(straight)) * alpha;
                pixel[c] = quint16(std::clamp(out * 65535.0 + 0.5, 0.0, 65535.0));
            }
        }
    }
    deep = wide;
    return true;
}

bool applyDeepExposure(QImage &deep, const ExposureSettings &settings)
{
    if (deep.isNull())
        return false;
    const ExposureSettings normalised = settings.normalised();
    const double scale = std::pow(2.0, normalised.exposure);
    QImage wide = canonicalDeep(deep);
    mapDeepPixels(wide, [&normalised, scale](double encoded) {
        double linear = encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
        linear = std::pow(std::max(0.0, linear * scale + normalised.offset), 1 / normalised.gamma);
        return linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - 0.055;
    });
    deep = wide;
    return true;
}

bool applyDeepCurves(QImage &deep, const Adjustment &adjustment)
{
    if (deep.isNull() || adjustment.curves.isEmpty())
        return false;
    QImage wide = canonicalDeep(deep);
    for (int y = 0; y < wide.height(); ++y) {
        auto *line = reinterpret_cast<quint16 *>(wide.scanLine(y));
        for (int x = 0; x < wide.width(); ++x) {
            quint16 *pixel = line + x * 4;
            const double alpha = pixel[3] / 65535.0;
            if (alpha <= 0.0)
                continue;
            for (int c = 0; c < 3; ++c) {
                const double straight = pixel[c] / 65535.0 / alpha;
                const double out = std::clamp(curveValueAt(adjustment, c, straight), 0.0, 1.0) * alpha;
                pixel[c] = quint16(std::clamp(out * 65535.0 + 0.5, 0.0, 65535.0));
            }
        }
    }
    deep = wide;
    return true;
}
namespace {

/// The tonal weights the color-balance kernel uses, written out here rather than taken from the
/// kernel's own static helper, so the ported C stays as it was: shadows fade out by a quarter,
/// highlights fade in over the same span, and midtones are the product of both flanks.
void deepTonalWeights(double value, double *shadow, double *mid, double *highlight)
{
    const double a = 0.25, b = 0.333, scale = 0.7;
    const auto clamp01 = [](double v) { return std::clamp(v, 0.0, 1.0); };
    const double s = clamp01((value - b) / -a + 0.5);
    const double h = clamp01((value + b - 1.0) / a + 0.5);
    const double m1 = clamp01((value - b) / a + 0.5);
    const double m2 = clamp01((value + b - 1.0) / -a + 0.5);
    *shadow = s * scale;
    *mid = m1 * m2 * scale;
    *highlight = h * scale;
}

} // namespace

bool applyDeepGradientMap(QImage &deep, const Adjustment &adjustment)
{
    if (deep.isNull())
        return false;
    const bool reversed = adjustment.gradientReversed;
    const AdjustmentColor dark = reversed ? adjustment.gradientHighlights : adjustment.gradientShadows;
    const AdjustmentColor light = reversed ? adjustment.gradientShadows : adjustment.gradientHighlights;
    QImage wide = canonicalDeep(deep);
    for (int y = 0; y < wide.height(); ++y) {
        auto *line = reinterpret_cast<quint16 *>(wide.scanLine(y));
        for (int x = 0; x < wide.width(); ++x) {
            quint16 *pixel = line + x * 4;
            const double alpha = pixel[3] / 65535.0;
            if (alpha <= 0.0)
                continue;
            double straight[3];
            for (int c = 0; c < 3; ++c)
                straight[c] = pixel[c] / 65535.0 / alpha;
            // The kernel picks its color by Rec.709 luminance; this asks the same gradient for it.
            const double level = 0.2126 * straight[0] + 0.7152 * straight[1] + 0.0722 * straight[2];
            const double from[3] = { dark.red, dark.green, dark.blue };
            const double to[3] = { light.red, light.green, light.blue };
            for (int c = 0; c < 3; ++c) {
                const double out = std::clamp(from[c] + (to[c] - from[c]) * level, 0.0, 1.0) * alpha;
                pixel[c] = quint16(std::clamp(out * 65535.0 + 0.5, 0.0, 65535.0));
            }
        }
    }
    deep = wide;
    return true;
}

bool applyDeepColorBalance(QImage &deep, const Adjustment &adjustment)
{
    if (deep.isNull() || adjustment.colorBalance.isIdentity())
        return false;
    const ColorBalanceSettings &settings = adjustment.colorBalance;
    const double shadows[3] = { settings.shadowCyanRed / 100.0, settings.shadowMagentaGreen / 100.0,
                                settings.shadowYellowBlue / 100.0 };
    const double midtones[3] = { settings.midCyanRed / 100.0, settings.midMagentaGreen / 100.0,
                                 settings.midYellowBlue / 100.0 };
    const double highlights[3] = { settings.highlightCyanRed / 100.0, settings.highlightMagentaGreen / 100.0,
                                   settings.highlightYellowBlue / 100.0 };
    const bool preserve = settings.preserveLuminosity;
    QImage wide = canonicalDeep(deep);
    for (int y = 0; y < wide.height(); ++y) {
        auto *line = reinterpret_cast<quint16 *>(wide.scanLine(y));
        for (int x = 0; x < wide.width(); ++x) {
            quint16 *pixel = line + x * 4;
            const double alpha = pixel[3] / 65535.0;
            if (alpha <= 0.0)
                continue;
            double straight[3];
            for (int c = 0; c < 3; ++c)
                straight[c] = pixel[c] / 65535.0 / alpha;
            // Rec.601, the weights the kernel uses before and after the shift.
            const double before = 0.299 * straight[0] + 0.587 * straight[1] + 0.114 * straight[2];
            for (int c = 0; c < 3; ++c) {
                double s = 0, m = 0, h = 0;
                deepTonalWeights(straight[c], &s, &m, &h);
                straight[c] = std::clamp(straight[c] + shadows[c] * s + midtones[c] * m + highlights[c] * h,
                                         0.0, 1.0);
            }
            if (preserve) {
                const double after = 0.299 * straight[0] + 0.587 * straight[1] + 0.114 * straight[2];
                if (after > 0.0001) {
                    const double ratio = before / after;
                    for (int c = 0; c < 3; ++c)
                        straight[c] = std::clamp(straight[c] * ratio, 0.0, 1.0);
                }
            }
            for (int c = 0; c < 3; ++c)
                pixel[c] = quint16(std::clamp(straight[c] * alpha * 65535.0 + 0.5, 0.0, 65535.0));
        }
    }
    deep = wide;
    return true;
}
bool applyDeepBlackWhite(QImage &deep, const Adjustment &adjustment)
{
    if (deep.isNull())
        return false;
    const BlackWhiteSettings &settings = adjustment.blackWhite;
    // The kernel's order: red, yellow, green, cyan, blue, magenta.
    const double weights[6] = { settings.reds / 100.0, settings.yellows / 100.0, settings.greens / 100.0,
                               settings.cyans / 100.0, settings.blues / 100.0, settings.magentas / 100.0 };
    const bool tint = settings.tint && settings.tintSaturation > 0;
    const double tintSaturation = settings.tintSaturation / 100.0;
    QImage wide = canonicalDeep(deep);
    for (int y = 0; y < wide.height(); ++y) {
        auto *line = reinterpret_cast<quint16 *>(wide.scanLine(y));
        for (int x = 0; x < wide.width(); ++x) {
            quint16 *pixel = line + x * 4;
            const double alpha = pixel[3] / 65535.0;
            if (alpha <= 0.0)
                continue;
            double rgb[3];
            for (int c = 0; c < 3; ++c)
                rgb[c] = std::min(1.0, pixel[c] / 65535.0 / alpha);
            const double mx = std::max({rgb[0], rgb[1], rgb[2]});
            const double mn = std::min({rgb[0], rgb[1], rgb[2]});
            const double md = rgb[0] + rgb[1] + rgb[2] - mx - mn;
            // Which color the brightest channel names, and which one the middle sits nearer.
            int primary = 0;
            int secondary = 1;
            if (mx == rgb[0]) {
                primary = 0;
                secondary = rgb[1] >= rgb[2] ? 1 : 5;
            } else if (mx == rgb[1]) {
                primary = 2;
                secondary = rgb[0] >= rgb[2] ? 1 : 3;
            } else {
                primary = 4;
                secondary = rgb[1] >= rgb[0] ? 3 : 5;
            }
            const double gray = std::clamp(mn + (md - mn) * weights[secondary] + (mx - md) * weights[primary],
                                          0.0, 1.0);
            double out[3] = { gray, gray, gray };
            if (tint) {
                // The gray becomes the lightness of a color at the chosen hue.
                const double c = (1.0 - std::abs(2.0 * gray - 1.0)) * tintSaturation;
                const double hp = std::fmod(settings.tintHue, 360.0) / 60.0;
                const double xx = c * (1.0 - std::abs(std::fmod(hp, 2.0) - 1.0));
                double r1 = 0, g1 = 0, b1 = 0;
                if (hp < 1) { r1 = c; g1 = xx; }
                else if (hp < 2) { r1 = xx; g1 = c; }
                else if (hp < 3) { g1 = c; b1 = xx; }
                else if (hp < 4) { g1 = xx; b1 = c; }
                else if (hp < 5) { r1 = xx; b1 = c; }
                else { r1 = c; b1 = xx; }
                const double m = gray - c / 2.0;
                out[0] = std::clamp(r1 + m, 0.0, 1.0);
                out[1] = std::clamp(g1 + m, 0.0, 1.0);
                out[2] = std::clamp(b1 + m, 0.0, 1.0);
            }
            for (int c = 0; c < 3; ++c)
                pixel[c] = quint16(std::clamp(out[c] * alpha * 65535.0 + 0.5, 0.0, 65535.0));
        }
    }
    deep = wide;
    return true;
}
namespace {

/// The grain field's two hashes, the same ones the kernel uses: a lattice value at a point, and the
/// smooth seeded noise whose features follow `scale`, with a triangular spread closer to film than
/// flat noise. Written out here so the ported C stays as it was.
quint32 grainMix32(quint32 x)
{
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

double grainLattice(qint64 ix, qint64 iy, quint32 seed)
{
    const quint32 h = grainMix32(quint32(ix) * 0x9E3779B1U
                                 ^ grainMix32(quint32(iy) * 0x85EBCA77U ^ seed));
    return double(h & 0xFFFFU) / 65535.0 + double(h >> 16) / 65535.0 - 1.0;
}

double grainField(double u, double v, double scale, quint32 seed)
{
    const double cellX = std::floor(u / scale);
    const double cellY = std::floor(v / scale);
    double tx = u / scale - cellX;
    double ty = v / scale - cellY;
    tx = tx * tx * (3.0 - 2.0 * tx);
    ty = ty * ty * (3.0 - 2.0 * ty);
    const qint64 ix = qint64(cellX);
    const qint64 iy = qint64(cellY);
    const double n00 = grainLattice(ix, iy, seed);
    const double n10 = grainLattice(ix + 1, iy, seed);
    const double n01 = grainLattice(ix, iy + 1, seed);
    const double n11 = grainLattice(ix + 1, iy + 1, seed);
    const double top = n00 + (n10 - n00) * tx;
    const double bottom = n01 + (n11 - n01) * tx;
    // Blending neighbouring lattice values narrows the spread; restore approximately its range.
    return (top + (bottom - top) * ty) * 1.6;
}

} // namespace

bool applyDeepGrain(QImage &deep, const Adjustment &adjustment, const AdjustmentContext &context)
{
    const GrainSettings &settings = adjustment.grain;
    if (deep.isNull() || settings.amount <= 0 || context.unitsPerPixel <= 0)
        return false;
    const double size = settings.size > 0 ? settings.size : 1.0;
    // The same amount and roughness the kernel works out, in sixteen-bit units rather than eight.
    const double strength = std::min(settings.amount, 100.0) / 100.0 * 0.35 * 65535.0;
    const double rough = std::clamp(settings.roughness / 100.0, 0.0, 1.0);
    const quint32 seed = settings.seed;
    const quint32 fineSeed = grainMix32(seed ^ 0xA511E9B3U);
    const double detailSize = std::max(0.5, size * 0.35);
    QImage wide = canonicalDeep(deep);
    for (int y = 0; y < wide.height(); ++y) {
        const double v = context.documentOrigin.y() + (double(y) + 0.5) * context.unitsPerPixel;
        auto *line = reinterpret_cast<quint16 *>(wide.scanLine(y));
        for (int x = 0; x < wide.width(); ++x) {
            quint16 *pixel = line + x * 4;
            const double alpha = pixel[3] / 65535.0;
            if (alpha <= 0.0)
                continue;
            const double u = context.documentOrigin.x() + (double(x) + 0.5) * context.unitsPerPixel;
            const double smooth = grainField(u, v, size, seed);
            const double fine = grainField(u, v, detailSize, fineSeed);
            const double noise = smooth + (fine - smooth) * rough;
            double straight[3];
            for (int c = 0; c < 3; ++c)
                straight[c] = pixel[c] / 65535.0 / alpha;
            const double level = std::min(1.0, 0.2126 * straight[0] + 0.7152 * straight[1] + 0.0722 * straight[2]);
            // Film grain shows most in the midtones, exactly as the kernel has it.
            const double delta = noise * strength * (0.4 + 2.4 * level * (1.0 - level));
            for (int c = 0; c < 3; ++c) {
                const double out = std::clamp(straight[c] * 65535.0 + delta, 0.0, 65535.0) * alpha;
                pixel[c] = quint16(std::clamp(out + 0.5, 0.0, 65535.0));
            }
        }
    }
    deep = wide;
    return true;
}
bool applyDeepHueSaturation(QImage &deep, const Adjustment &adjustment)
{
    if (deep.isNull())
        return false;
    // The very cube the eight-bit path uses, sampled with the 16-bit kernel: a layer keeps its steps
    // through the same hue and saturation the dialog sets.
    const QVector<float> cube = hueSaturationCube(adjustment);
    if (cube.isEmpty())
        return false;
    QImage wide = canonicalDeep(deep);
    deep_cube_apply(reinterpret_cast<uint16_t *>(wide.bits()), size_t(wide.bytesPerLine()), size_t(wide.width()),
                    size_t(wide.height()), cube.constData(), kHueSaturationCubeDimension);
    deep = wide;
    return true;
}
bool applyDeepGaussianBlur(QImage &deep, double sigma)
{
    if (deep.isNull())
        return false;
    QImage wide = canonicalDeep(deep);
    gaussianBlurDeep(wide, sigma);
    deep = wide;
    return true;
}

bool applyDeepMotionBlur(QImage &deep, double angleDegrees, double distance)
{
    if (deep.isNull() || distance < 1.0)
        return false;
    QImage wide = canonicalDeep(deep);
    motionBlurDeep(wide, angleDegrees, distance);
    deep = wide;
    return true;
}
bool applyDeepAddNoise(QImage &deep, double amount, bool gaussian, bool monochromatic, uint32_t seed,
                       qint64 originX, qint64 originY)
{
    if (deep.isNull() || amount <= 0)
        return false;
    QImage wide = canonicalDeep(deep);
    addNoiseDeep(wide, amount, gaussian, monochromatic, seed, originX, originY);
    deep = wide;
    return true;
}
bool applyFilterToDeep(FilterKind kind, QImage &deep, const FilterSettings &settings)
{
    if (deep.isNull())
        return false;
    if (deep.format() != QImage::Format_RGBA64_Premultiplied)
        deep = deep.convertToFormat(QImage::Format_RGBA64_Premultiplied);

    switch (kind) {
    case FilterKind::GaussianBlur:
        gaussianBlurDeep(deep, std::clamp(settings.radius, 0.1, 250.0));
        return true;
    case FilterKind::MotionBlur:
        motionBlurDeep(deep, std::clamp(settings.angle, -90.0, 90.0), std::clamp(settings.distance, 1.0, 2000.0));
        return true;
    case FilterKind::AddNoise:
        addNoiseDeep(deep, std::clamp(settings.amount, 0.1, 400.0), settings.gaussian, settings.monochromatic,
                     settings.seed, 0, 0);
        return true;
    case FilterKind::ProgressiveBlur: {
        // The same ramp the eight-bit filter uses, with the level stack built at this depth.
        const double from = settings.progressiveInverted ? settings.progressiveTo : settings.progressiveFrom;
        const double to = settings.progressiveInverted ? settings.progressiveFrom : settings.progressiveTo;
        const double strongest = std::max(from, to);
        if (strongest <= 0.5)
            return true;

        const QPointF start = settings.progressiveHasLine ? settings.progressiveStart
                                                          : QPointF(deep.width() * 0.5, 0);
        const QPointF end = settings.progressiveHasLine ? settings.progressiveEnd
                                                        : QPointF(deep.width() * 0.5, deep.height());
        const QPointF span = end - start;
        const double length2 = span.x() * span.x() + span.y() * span.y();
        const double length = std::sqrt(length2);

        constexpr int steps = 8;
        QVector<QImage> levels;
        levels.reserve(steps + 1);
        for (int step = 0; step <= steps; ++step) {
            QImage level = deep;
            const double radius = strongest * step / steps;
            if (radius > 0.3)
                gaussianBlurDeep(level, radius / 3.0); // a radius is about three sigmas
            levels.push_back(level);
        }

        for (int y = 0; y < deep.height(); ++y) {
            auto *line = reinterpret_cast<quint16 *>(deep.scanLine(y));
            for (int x = 0; x < deep.width(); ++x) {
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
                const auto *near = reinterpret_cast<const quint16 *>(levels[size_t(low)].constScanLine(y)) + x * 4;
                const auto *far = reinterpret_cast<const quint16 *>(levels[size_t(high)].constScanLine(y)) + x * 4;
                for (int channel = 0; channel < 4; ++channel)
                    line[x * 4 + channel] =
                        quint16(std::lround(near[channel] + (far[channel] - near[channel]) * blend));
            }
        }
        return true;
    }
    default:
        return false;
    }
}
bool applyAdjustmentToDeep(const Adjustment &adjustment, QImage &deep, const AdjustmentContext &context)
{
    if (adjustment.kind == AdjustmentKind::Levels)
        return applyDeepLevels(deep, adjustment);
    if (adjustment.kind == AdjustmentKind::Curves)
        return applyDeepCurves(deep, adjustment);
    if (adjustment.kind == AdjustmentKind::GradientMap)
        return applyDeepGradientMap(deep, adjustment);
    if (adjustment.kind == AdjustmentKind::ColorBalance)
        return applyDeepColorBalance(deep, adjustment);
    if (adjustment.kind == AdjustmentKind::BlackWhite)
        return applyDeepBlackWhite(deep, adjustment);
    if (adjustment.kind == AdjustmentKind::Grain)
        return applyDeepGrain(deep, adjustment, context);
    if (adjustment.kind == AdjustmentKind::HueSaturation)
        return applyDeepHueSaturation(deep, adjustment);
    if (adjustment.kind == AdjustmentKind::GaussianBlur)
        return applyDeepGaussianBlur(deep, std::clamp(adjustment.blurRadius, 0.1, 250.0));
    if (adjustment.kind == AdjustmentKind::MotionBlur)
        return applyDeepMotionBlur(deep, std::clamp(adjustment.motionAngle, -90.0, 90.0),
                                   std::clamp(adjustment.motionDistance, 1.0, 2000.0));
    if (adjustment.kind == AdjustmentKind::AddNoise)
        return applyDeepAddNoise(deep, std::clamp(adjustment.noiseAmount, 0.1, 400.0), adjustment.noiseGaussian,
                                 adjustment.noiseMonochromatic, adjustment.noiseSeed,
                                 qint64(context.documentOrigin.x()), qint64(context.documentOrigin.y()));
    if (adjustment.kind == AdjustmentKind::Exposure)
        return applyDeepExposure(deep, adjustment.exposure);
    if (adjustment.kind == AdjustmentKind::Invert) {
        // Inverting is exact at any depth: one minus the straight value, with nothing to look up.
        QImage wide = canonicalDeep(deep);
        mapDeepPixels(wide, [](double value) { return 1.0 - value; });
        deep = wide;
        return true;
    }
    return false;
}
bool applyHdrLevels(QImage &hdr, const Adjustment &adjustment)
{
    if (hdr.isNull() || adjustment.levelsRanges.size() < 4)
        return false;
    QImage wide = canonicalHdr(hdr);
    const LevelRange rgb = adjustment.levelsRanges[0].normalised();
    LevelRange channels[3] = { adjustment.levelsRanges[1].normalised(), adjustment.levelsRanges[2].normalised(),
                               adjustment.levelsRanges[3].normalised() };
    for (int y = 0; y < wide.height(); ++y) {
        auto *line = reinterpret_cast<quint16 *>(wide.scanLine(y));
        for (int x = 0; x < wide.width(); ++x) {
            quint16 *pixel = line + x * 4;
            const float alpha = deep_half_value(pixel[3]);
            if (!(alpha > 0.0f))
                continue;
            for (int c = 0; c < 3; ++c) {
                // The table works on the straight, encoded value, and so does this: the alpha is
                // taken out, the two ranges are applied, and the alpha goes back on.
                const double straight = deep_half_value(pixel[c]) / alpha;
                const double first = channels[c].appliedToHdr(straight);
                const double out = rgb.appliedToHdr(first);
                pixel[c] = deep_half_bits(float(out * alpha));
            }
        }
    }
    hdr = wide;
    return true;
}
bool hdrToSixteenBit(Project &project, const QUuid &id)
{
    const auto found = project.hdr.constFind(id);
    if (found == project.hdr.constEnd() || found->isNull())
        return false;
    // Sixteen bits cannot hold anything past white, so those values become white: this is what
    // Layer > Convert to 16 Bits does, and why it is worth keeping the HDR layer instead.
    const QImage deep = canonicalDeep(found->convertToFormat(QImage::Format_RGBA64_Premultiplied));
    project.deep.insert(id, deep);
    project.images.insert(id, ditheredFromDeep(deep));
    project.hdr.remove(id);
    return true;
}
QImage flattenedDeep(const QImage &deep, const QImage &painted, const QImage &base)
{
    if (deep.isNull())
        return deep;
    QImage wide = canonicalDeep(deep);
    if (painted.isNull() || base.isNull() || painted.size() != wide.size() || base.size() != wide.size())
        return wide;
    // The kernels read bytes in R, G, B, A order, so the premultiplied buffers are made in the
    // RGBA layout on purpose: Surface::toPremultiplied converts to ARGB32, which is B, G, R, A in
    // memory on little-endian machines and would swap red with blue.
    const QImage paintedPremultiplied = painted.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const QImage basePremultiplied = base.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (paintedPremultiplied.size() != wide.size() || basePremultiplied.size() != wide.size())
        return wide;
    deep_take_painted(reinterpret_cast<uint16_t *>(wide.bits()), size_t(wide.bytesPerLine()),
                      paintedPremultiplied.constBits(), basePremultiplied.constBits(),
                      size_t(paintedPremultiplied.bytesPerLine()), size_t(wide.width()), size_t(wide.height()));
    return wide;
}

QImage flattenedHdr(const QImage &hdr, const QImage &painted, const QImage &base)
{
    if (hdr.isNull())
        return hdr;
    QImage wide = canonicalHdr(hdr);
    if (painted.isNull() || base.isNull() || painted.size() != wide.size() || base.size() != wide.size())
        return wide;
    // Same channel-order care as the 16-bit case: the kernel wants R, G, B, A bytes.
    const QImage paintedPremultiplied = painted.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const QImage basePremultiplied = base.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (paintedPremultiplied.size() != wide.size() || basePremultiplied.size() != wide.size())
        return wide;
    deep_take_painted_hdr(reinterpret_cast<uint16_t *>(wide.bits()), size_t(wide.bytesPerLine()),
                          paintedPremultiplied.constBits(), basePremultiplied.constBits(),
                          size_t(paintedPremultiplied.bytesPerLine()), size_t(wide.width()),
                          size_t(wide.height()));
    return wide;
}

} // namespace comp
