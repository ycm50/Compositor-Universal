#pragma once
//
// Neighborhood filters: Gaussian blur, motion blur and noise. They work on premultiplied
// RGBA8888, which is also what the adjustment kernels expect, so an adjustment can blur
// without a detour through another format.

#include <QImage>

#include <cstdint>

namespace comp {

/// A Gaussian blur of `sigma` pixels, separated into two passes. Premultiplied alpha keeps
/// transparent pixels from bleeding color into their neighbors.
void gaussianBlur(QImage &premultiplied, double sigma);

/// The same two blurs for a sixteen-bit premultiplied image, so a deep layer keeps its precision
/// through them rather than being blurred at eight bits and folded back.
void gaussianBlurDeep(QImage &premultiplied, double sigma);
void motionBlurDeep(QImage &premultiplied, double angleDegrees, double distance);
void addNoiseDeep(QImage &premultiplied, double amount, bool gaussian, bool monochromatic, uint32_t seed,
                  qint64 originX, qint64 originY);

/// An even streak of `distance` pixels at `angleDegrees`, the way Photoshop smears (the
/// original handed this to Core Image, whose streak tapers; this one is even).
void motionBlur(QImage &premultiplied, double angleDegrees, double distance);

/// Photoshop's Add Noise, on premultiplied pixels. `amount` is its percentage, and each
/// pixel's noise depends only on its position and `seed`.
void addNoise(QImage &premultiplied, double amount, bool gaussian, bool monochromatic, uint32_t seed,
              qint64 originX = 0, qint64 originY = 0);

} // namespace comp
