#pragma once
//
// Photoshop's blend modes, as the original app composites them.
//
// The modes themselves are the ones Photoshop documents, and they are applied the way the
// original does it: on straight (gamma-encoded sRGB) colors, never on linear light, and
// with the general "blend then composite" formula rather than a premultiplied shortcut, so
// soft brush edges come out as Photoshop draws them.

#include "Types.h"

#include <QImage>
#include <QPoint>

namespace comp {

struct Color3 {
    double r = 0;
    double g = 0;
    double b = 0;
};

/// The blend function alone, on 0…1 channels: what a mode does to one pixel's color with no
/// regard to alpha. `mode` must be separable (see `isSeparable`).
double blendChannel(BlendMode mode, double backdrop, double source);

/// The same, for every mode: Hue, Saturation, Color and Luminosity read all three channels.
Color3 blendColor(BlendMode mode, const Color3 &backdrop, const Color3 &source);

/// Composites `source` — premultiplied, the size of the region it covers — into `canvas`
/// (straight RGBA8888) with its top-left at `offset`. `opacity` scales the source's alpha.
void blendPremultiplied(QImage &canvas, const QImage &source, QPoint offset, BlendMode mode,
                        double opacity);

} // namespace comp
