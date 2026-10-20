/// The adjustments, worked out for the GPU.
///
/// A per-pixel adjustment is a function from one colour to another, so the GPU only needs the
/// function's values: 256 of them per channel, and 256 keyed by luminance for the ones that work on
/// brightness rather than on channels. Those tables are filled by running the CPU's own
/// `applyAdjustment` over a ramp, so the two sides cannot drift apart: there is one implementation of
/// the arithmetic and this file only samples it.
///
/// The neighbourhood kinds are described rather than tabulated: a blur is the same kernel the CPU
/// builds, and noise is the same hash, both stated in the shader. What is checked here is only
/// whether one dispatch can carry the parameters at all.

#include "GpuCanvas.h"

#include "Adjustment.h"

#include <algorithm>
#include <cmath>

namespace comp {
namespace {

/// A ramp of `size` pixels: `channel` is the one varying, the others stay at zero. A negative
/// `channel` varies all three together, which is the gray ramp the luminance table wants.
QImage ramp(int size, int channel)
{
    // Premultiplied, because that is the surface `applyAdjustment` works on; with a full alpha the
    // two formats hold the same bytes, so the table is unaffected by the choice.
    QImage image(size, 1, QImage::Format_RGBA8888_Premultiplied);
    for (int x = 0; x < size; ++x) {
        const int value = x * 255 / (size - 1);
        int channels[3] = { 0, 0, 0 };
        if (channel >= 0)
            channels[channel] = value;
        else
            channels[0] = channels[1] = channels[2] = value;
        image.setPixelColor(x, 0, QColor(channels[0], channels[1], channels[2], 255));
    }
    return image;
}

/// Runs the adjustment over a ramp and returns the result as a table, straight RGBA.
QImage table(const Adjustment &adjustment, int channel)
{
    QImage image = ramp(256, channel);
    AdjustmentContext context;
    if (!applyAdjustment(adjustment, image, context))
        return QImage();
    return image.convertToFormat(QImage::Format_RGBA8888);
}

} // namespace

bool makeGpuAdjustment(const Adjustment &adjustment, GpuAdjustment *out)
{
    if (!out)
        return false;
    *out = GpuAdjustment();

    // The neighbourhood kinds first: they carry parameters rather than tables.
    switch (adjustment.kind) {
    case AdjustmentKind::GaussianBlur: {
        // The CPU clamps sigma to at least 0.1; a kernel of radius ceil(3 sigma) is what one dispatch
        // walks, so anything past a radius of 96 is left to the CPU rather than looped for seconds.
        const double sigma = std::clamp(adjustment.blurRadius, 0.1, 250.0);
        if (std::ceil(sigma * 3.0) > 96.0)
            return false;
        out->kind = GpuAdjustment::Kind::GaussianBlur;
        out->sigma = sigma;
        return true;
    }
    case AdjustmentKind::MotionBlur: {
        const double distance = std::clamp(adjustment.motionDistance, 1.0, 2000.0);
        if (std::ceil(distance) + 1.0 > 512.0)
            return false;
        out->kind = GpuAdjustment::Kind::MotionBlur;
        out->angle = std::clamp(adjustment.motionAngle, -90.0, 90.0);
        out->distance = distance;
        return true;
    }
    case AdjustmentKind::AddNoise:
        out->kind = GpuAdjustment::Kind::Noise;
        out->amount = std::clamp(adjustment.noiseAmount, 0.1, 400.0);
        out->noiseGaussian = adjustment.noiseGaussian;
        out->monochromeNoise = adjustment.noiseMonochromatic;
        out->seed = adjustment.noiseSeed;
        return true;
    default:
        break;
    }

    // Then the per-pixel maps.
    bool byLuminance = false;
    switch (adjustment.kind) {
    case AdjustmentKind::Curves:
    case AdjustmentKind::Exposure:
    case AdjustmentKind::Invert:
        byLuminance = false;
        break;
    case AdjustmentKind::ColorBalance:
        // Preserving luminosity would make the result of one channel depend on the other two, which
        // no per-channel table can express; without it each channel stands on its own.
        if (adjustment.colorBalance.preserveLuminosity)
            return false;
        byLuminance = false;
        break;
    case AdjustmentKind::GradientMap:
        byLuminance = true;
        break;
    case AdjustmentKind::BlackWhite:
        // Black and white mixes six colour ranges, so a pixel's result depends on its hue and not
        // just on its brightness: a one-dimensional table is not enough, and a table that is nearly
        // right is worse than none. It stays on the CPU until it gets a three-dimensional one.
        return false;
    default:
        // Hue/Saturation needs a colour cube, Levels a different parameterisation per channel, and
        // Grain its own size and roughness fields.
        return false;
    }

    if (!byLuminance) {
        // Each channel varies on its own, so each one gets its own ramp: per-channel curves are
        // common and a single gray ramp would flatten them.
        const QImage red = table(adjustment, 0);
        const QImage green = table(adjustment, 1);
        const QImage blue = table(adjustment, 2);
        if (red.isNull() || green.isNull() || blue.isNull())
            return false;
        QImage lut(256, 1, QImage::Format_RGBA8888);
        for (int x = 0; x < 256; ++x) {
            lut.setPixelColor(x, 0,
                              QColor(red.pixelColor(x, 0).red(), green.pixelColor(x, 0).green(),
                                     blue.pixelColor(x, 0).blue(), 255));
        }
        out->channelLut = lut;
        out->luminanceLut = ramp(256, -1).convertToFormat(QImage::Format_RGBA8888);
    } else {
        out->luminanceLut = table(adjustment, -1);
        if (out->luminanceLut.isNull())
            return false;
        out->channelLut = ramp(256, -1).convertToFormat(QImage::Format_RGBA8888);
    }
    out->byLuminance = byLuminance;
    out->kind = GpuAdjustment::Kind::Table;
    return true;
}

} // namespace comp
