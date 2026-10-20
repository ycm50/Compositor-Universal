/// The colour adjustments, turned into lookup tables for the GPU.
///
/// A per-pixel adjustment is a function from one colour to another, so the GPU only needs the
/// function's values: 256 of them per channel, and 256 keyed by luminance for the ones that work on
/// brightness rather than on channels. The tables are filled by running the CPU's own
/// `applyAdjustment` over a ramp, so the two sides cannot drift apart: there is one implementation of
/// the arithmetic and this file only samples it.
///
/// The blur adjustments need a neighbourhood and the noise ones need a random source, so they have no
/// table and are reported as not handled here.

#include "GpuCanvas.h"

#include "Adjustment.h"

namespace comp {
namespace {

/// A ramp of `size` pixels: `channel` is the one varying, the others stay at `other`. Alpha is full,
/// which is what makes a premultiplied picture the same as a straight one.
QImage ramp(int size, int channel, int other)
{
    // Premultiplied, because that is the surface `applyAdjustment` works on; with a full alpha the
    // two formats hold the same bytes, so the table is unaffected by the choice.
    QImage image(size, 1, QImage::Format_RGBA8888_Premultiplied);
    for (int x = 0; x < size; ++x) {
        const int value = x * 255 / (size - 1);
        int channels[3] = { other, other, other };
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
    QImage image = ramp(256, channel, 0);
    AdjustmentContext context;
    if (!applyAdjustment(adjustment, image, context))
        return QImage();
    return image.convertToFormat(QImage::Format_RGBA8888);
}

} // namespace

bool makeAdjustmentLuts(const Adjustment &adjustment, GpuAdjustment *out)
{
    if (!out)
        return false;
    *out = GpuAdjustment();

    switch (adjustment.kind) {
    case AdjustmentKind::Curves:
    case AdjustmentKind::Exposure:
    case AdjustmentKind::Invert:
        out->byLuminance = false;
        break;
    case AdjustmentKind::ColorBalance:
        // Preserving luminosity would make the result of one channel depend on the other two, which
        // no per-channel table can express; without it each channel stands on its own.
        if (adjustment.colorBalance.preserveLuminosity)
            return false;
        out->byLuminance = false;
        break;
    case AdjustmentKind::GradientMap:
        out->byLuminance = true;
        break;
    case AdjustmentKind::HueSaturation:
    case AdjustmentKind::Levels:
    case AdjustmentKind::GaussianBlur:
    case AdjustmentKind::MotionBlur:
    case AdjustmentKind::AddNoise:
    case AdjustmentKind::Grain:
        return false; // a neighbourhood, a cube, or a random source: no table can carry these
    case AdjustmentKind::BlackWhite:
        // Black and white mixes six colour ranges, so a pixel's result depends on its hue and not
        // just on its brightness: a one-dimensional table is not enough, and a table that is nearly
        // right is worse than none. It stays on the CPU until it gets a three-dimensional one.
        return false;
    }

    if (!out->byLuminance) {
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
        out->luminanceLut = ramp(256, -1, 0).convertToFormat(QImage::Format_RGBA8888);
    } else {
        out->luminanceLut = table(adjustment, -1);
        if (out->luminanceLut.isNull())
            return false;
        out->channelLut = ramp(256, -1, 0).convertToFormat(QImage::Format_RGBA8888);
    }
    out->active = true;
    return true;
}

} // namespace comp
