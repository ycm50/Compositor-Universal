#include "Blend.h"

#include "Surface.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace comp {
namespace {

constexpr double kEpsilon = 1e-9;

inline double clamp01(double value)
{
    return std::clamp(value, 0.0, 1.0);
}

// Luminance as Photoshop and the PDF specification compute it for Hue, Saturation, Color
// and Luminosity. Not Rec. 709: the modes were defined with these weights.
inline double luminance(double r, double g, double b)
{
    return 0.3 * r + 0.59 * g + 0.11 * b;
}

// --- Separable modes --------------------------------------------------------------

double fNormal(double, double cs) { return cs; }
double fDarken(double cb, double cs) { return std::min(cb, cs); }
double fMultiply(double cb, double cs) { return cb * cs; }
double fLinearBurn(double cb, double cs) { return std::max(0.0, cb + cs - 1.0); }
double fLighten(double cb, double cs) { return std::max(cb, cs); }
double fScreen(double cb, double cs) { return cb + cs - cb * cs; }
double fLinearDodge(double cb, double cs) { return std::min(1.0, cb + cs); }
double fDifference(double cb, double cs) { return std::abs(cb - cs); }
double fExclusion(double cb, double cs) { return cb + cs - 2.0 * cb * cs; }
double fSubtract(double cb, double cs) { return std::max(0.0, cb - cs); }

double fColorBurn(double cb, double cs)
{
    if (cb >= 1.0)
        return 1.0;
    if (cs <= 0.0)
        return 0.0;
    return 1.0 - std::min(1.0, (1.0 - cb) / cs);
}

double fColorDodge(double cb, double cs)
{
    if (cb <= 0.0)
        return 0.0;
    if (cs >= 1.0)
        return 1.0;
    return std::min(1.0, cb / (1.0 - cs));
}

double fOverlay(double cb, double cs)
{
    return cb <= 0.5 ? 2.0 * cb * cs : 1.0 - 2.0 * (1.0 - cb) * (1.0 - cs);
}

double fHardLight(double cb, double cs)
{
    return cs <= 0.5 ? 2.0 * cb * cs : 1.0 - 2.0 * (1.0 - cb) * (1.0 - cs);
}

double fSoftLight(double cb, double cs)
{
    if (cs <= 0.5)
        return cb - (1.0 - 2.0 * cs) * cb * (1.0 - cb);
    const double d = cb <= 0.25 ? ((16.0 * cb - 12.0) * cb + 4.0) * cb : std::sqrt(cb);
    return cb + (2.0 * cs - 1.0) * (d - cb);
}

double fVividLight(double cb, double cs)
{
    return cs <= 0.5 ? fColorBurn(cb, 2.0 * cs) : fColorDodge(cb, 2.0 * cs - 1.0);
}

double fLinearLight(double cb, double cs) { return clamp01(cb + 2.0 * cs - 1.0); }

double fPinLight(double cb, double cs)
{
    return cs <= 0.5 ? std::min(cb, 2.0 * cs) : std::max(cb, 2.0 * cs - 1.0);
}

// Photoshop adds the two colors and takes each channel to black or white, whichever the sum
// is nearer: the same as thresholding at one half.
double fHardMix(double cb, double cs) { return cb + cs >= 1.0 ? 1.0 : 0.0; }

double fDivide(double cb, double cs)
{
    if (cb <= 0.0)
        return 0.0;
    if (cs <= 0.0)
        return 1.0;
    return std::min(1.0, cb / cs);
}

using SeparableFn = double (*)(double, double);

SeparableFn separableFunction(BlendMode mode)
{
    switch (mode) {
    case BlendMode::Normal: return fNormal;
    case BlendMode::Darken: return fDarken;
    case BlendMode::Multiply: return fMultiply;
    case BlendMode::ColorBurn: return fColorBurn;
    case BlendMode::LinearBurn: return fLinearBurn;
    case BlendMode::Lighten: return fLighten;
    case BlendMode::Screen: return fScreen;
    case BlendMode::ColorDodge: return fColorDodge;
    case BlendMode::LinearDodge: return fLinearDodge;
    case BlendMode::Overlay: return fOverlay;
    case BlendMode::SoftLight: return fSoftLight;
    case BlendMode::HardLight: return fHardLight;
    case BlendMode::VividLight: return fVividLight;
    case BlendMode::LinearLight: return fLinearLight;
    case BlendMode::PinLight: return fPinLight;
    case BlendMode::HardMix: return fHardMix;
    case BlendMode::Difference: return fDifference;
    case BlendMode::Exclusion: return fExclusion;
    case BlendMode::Subtract: return fSubtract;
    case BlendMode::Divide: return fDivide;
    default: return fNormal;
    }
}

// --- Non-separable modes ----------------------------------------------------------

struct Triple {
    double channel[3];
};

inline double maxOf(const Triple &t) { return std::max({t.channel[0], t.channel[1], t.channel[2]}); }
inline double minOf(const Triple &t) { return std::min({t.channel[0], t.channel[1], t.channel[2]}); }

inline Triple clipColor(Triple color)
{
    const double lum = luminance(color.channel[0], color.channel[1], color.channel[2]);
    const double low = minOf(color);
    const double high = maxOf(color);
    if (low < 0.0) {
        const double denominator = lum - low;
        if (std::abs(denominator) > kEpsilon) {
            for (double &c : color.channel)
                c = lum + (c - lum) * lum / denominator;
        }
    }
    if (high > 1.0) {
        const double denominator = high - lum;
        if (std::abs(denominator) > kEpsilon) {
            for (double &c : color.channel)
                c = lum + (c - lum) * (1.0 - lum) / denominator;
        }
    }
    return color;
}

inline Triple setLuminance(Triple color, double lum)
{
    const double delta = lum - luminance(color.channel[0], color.channel[1], color.channel[2]);
    for (double &c : color.channel)
        c += delta;
    return clipColor(color);
}

inline double saturation(const Triple &t) { return maxOf(t) - minOf(t); }

/// Every channel moved to the requested saturation, keeping their order and the middle
/// one's place between them.
inline Triple setSaturation(Triple color, double sat)
{
    int indices[3] = {0, 1, 2};
    std::sort(indices, indices + 3, [&color](int a, int b) { return color.channel[a] < color.channel[b]; });
    const int smallest = indices[0], middle = indices[1], largest = indices[2];
    Triple result = color;
    if (color.channel[largest] - color.channel[smallest] > kEpsilon) {
        result.channel[middle] = (color.channel[middle] - color.channel[smallest]) * sat
            / (color.channel[largest] - color.channel[smallest]);
        result.channel[largest] = sat;
    } else {
        result.channel[middle] = 0.0;
        result.channel[largest] = 0.0;
    }
    result.channel[smallest] = 0.0;
    return result;
}

constexpr int kSeparable = -1;

int nonSeparableIndex(BlendMode mode)
{
    switch (mode) {
    case BlendMode::Hue: return 0;
    case BlendMode::Saturation: return 1;
    case BlendMode::Color: return 2;
    case BlendMode::Luminosity: return 3;
    default: return kSeparable;
    }
}

Triple nonSeparable(int kind, const Triple &cb, const Triple &cs)
{
    switch (kind) {
    case 0: // Hue: the source's hue on the backdrop's saturation and luminance.
        return setLuminance(setSaturation(cs, saturation(cb)),
                            luminance(cb.channel[0], cb.channel[1], cb.channel[2]));
    case 1: // Saturation: the source's saturation on the backdrop's hue and luminance.
        return setLuminance(setSaturation(cb, saturation(cs)),
                            luminance(cb.channel[0], cb.channel[1], cb.channel[2]));
    case 2: // Color: the source's hue and saturation on the backdrop's luminance.
        return setLuminance(cs, luminance(cb.channel[0], cb.channel[1], cb.channel[2]));
    default: // Luminosity: the source's luminance on the backdrop's hue and saturation.
        return setLuminance(cb, luminance(cs.channel[0], cs.channel[1], cs.channel[2]));
    }
}

// `value / 255.0` for every byte: the conversion each channel goes through on its way into and out
// of the 0…1 range. Tabulating it takes eight divisions a pixel out of the inner loop and cannot
// change a result — the table holds that same division, correctly rounded once instead of per pixel.
constexpr std::array<double, 256> makeUnitTable()
{
    std::array<double, 256> table{};
    for (int value = 0; value < 256; ++value)
        table[value] = value / 255.0;
    return table;
}

constexpr std::array<double, 256> kUnit = makeUnitTable();

inline uchar toByte(double value)
{
    return static_cast<uchar>(std::clamp(value * 255.0 + 0.5, 0.0, 255.0));
}

} // namespace

double blendChannel(BlendMode mode, double backdrop, double source)
{
    const SeparableFn function = separableFunction(mode);
    return clamp01(function(clamp01(backdrop), clamp01(source)));
}

Color3 blendColor(BlendMode mode, const Color3 &backdrop, const Color3 &source)
{
    Triple cb{{clamp01(backdrop.r), clamp01(backdrop.g), clamp01(backdrop.b)}};
    Triple cs{{clamp01(source.r), clamp01(source.g), clamp01(source.b)}};
    const int kind = nonSeparableIndex(mode);
    if (kind == kSeparable) {
        const SeparableFn function = separableFunction(mode);
        return {clamp01(function(cb.channel[0], cs.channel[0])),
                clamp01(function(cb.channel[1], cs.channel[1])),
                clamp01(function(cb.channel[2], cs.channel[2]))};
    }
    const Triple mixed = nonSeparable(kind, cb, cs);
    return {clamp01(mixed.channel[0]), clamp01(mixed.channel[1]), clamp01(mixed.channel[2])};
}

void blendPremultiplied(QImage &canvas, const QImage &source, QPoint offset, BlendMode mode, double opacity)
{
    if (canvas.format() != QImage::Format_RGBA8888 || source.format() != QImage::Format_ARGB32_Premultiplied)
        return;
    opacity = clamp01(opacity);
    if (opacity <= 0.0)
        return;

    const int left = std::max(0, offset.x());
    const int top = std::max(0, offset.y());
    const int right = std::min(canvas.width(), offset.x() + source.width());
    const int bottom = std::min(canvas.height(), offset.y() + source.height());
    if (right <= left || bottom <= top)
        return;

    const int kind = nonSeparableIndex(mode);
    const SeparableFn separable = separableFunction(mode);
    // Normal's function is the identity, so the loop below can skip the three indirect calls a
    // pixel that every other mode pays for.
    const bool plain = mode == BlendMode::Normal;
    // A full opacity, fully opaque source over a fully opaque backdrop makes the composite
    // collapse to the blend result itself (see the loop). Normal is the only mode that takes it:
    // the others would have to call their blend function inside the branch, which costs the
    // register allocation more than the shortcut saves.
    const bool collapse = opacity == 1.0 && plain;

    // Detaching is not thread safe: a shared canvas would be copied by several workers at once the
    // first time one of them asks for a writable scanline. Do it once, before any worker runs.
    canvas.detach();
    parallelForRows(bottom - top, [&](int y0, int y1) {
        for (int y = top + y0; y < top + y1; ++y) {
            const auto *srcLine = reinterpret_cast<const QRgb *>(source.constScanLine(y - offset.y()));
            uchar *dstLine = canvas.scanLine(y);
            for (int x = left; x < right; ++x) {
                const QRgb pixel = srcLine[x - offset.x()];
                const int sourceAlpha = qAlpha(pixel);
                if (sourceAlpha == 0)
                    continue;
                const double premultipliedAlpha = kUnit[sourceAlpha];
                const double alpha = premultipliedAlpha * opacity;
                if (alpha <= 0.0)
                    continue;
                // QPainter painted premultiplied; the modes want straight colors.
                const double sr = kUnit[qRed(pixel)] / premultipliedAlpha;
                const double sg = kUnit[qGreen(pixel)] / premultipliedAlpha;
                const double sb = kUnit[qBlue(pixel)] / premultipliedAlpha;

                uchar *dst = dstLine + x * 4;
                const int backdropAlpha = dst[3];
                const double da = kUnit[backdropAlpha];
                if (da <= 0.0) {
                    dst[0] = toByte(sr);
                    dst[1] = toByte(sg);
                    dst[2] = toByte(sb);
                    dst[3] = toByte(alpha);
                    continue;
                }
                // Full opacity, a fully opaque source over a fully opaque backdrop: the first and
                // the last term of the formula below are multiplied by zero and the result's alpha
                // is one, so the pixel is the blend result itself. That is the inside of every
                // filled layer, and skipping to it saves three divisions a pixel.
                if (collapse && sourceAlpha == 255 && backdropAlpha == 255) {
                    dst[0] = toByte(clamp01(sr));
                    dst[1] = toByte(clamp01(sg));
                    dst[2] = toByte(clamp01(sb));
                    continue;
                }
                const double br = kUnit[dst[0]];
                const double bg = kUnit[dst[1]];
                const double bb = kUnit[dst[2]];
                double mixR, mixG, mixB;
                if (plain) {
                    // fNormal is cs, and the mix is clamped where it is used, exactly as before.
                    mixR = clamp01(sr);
                    mixG = clamp01(sg);
                    mixB = clamp01(sb);
                } else if (kind == kSeparable) {
                    mixR = separable(br, sr);
                    mixG = separable(bg, sg);
                    mixB = separable(bb, sb);
                } else {
                    const Triple backdrop{{br, bg, bb}};
                    const Triple foreground{{sr, sg, sb}};
                    const Triple mixed = nonSeparable(kind, backdrop, foreground);
                    mixR = mixed.channel[0];
                    mixG = mixed.channel[1];
                    mixB = mixed.channel[2];
                }
                // (1 - αs)·αb·Cb + αs·αb·B(Cb,Cs) + αs·(1 - αb)·Cs, over the result's alpha.
                const double outAlpha = alpha + da * (1.0 - alpha);
                const double throughBackdrop = (1.0 - alpha) * da;
                const double overlap = alpha * da;
                const double throughSource = alpha * (1.0 - da);
                const auto channel = [&](double cb, double mix, double cs) {
                    return clamp01((throughBackdrop * cb + overlap * mix + throughSource * cs) / outAlpha);
                };
                dst[0] = toByte(channel(br, clamp01(mixR), sr));
                dst[1] = toByte(channel(bg, clamp01(mixG), sg));
                dst[2] = toByte(channel(bb, clamp01(mixB), sb));
                dst[3] = toByte(outAlpha);
            }
        }
    });
}

} // namespace comp
