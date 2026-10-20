#pragma once
//
// Camera Raw's Detail: the sharpening and the two noise reductions.
//
// Sharpening reads the picture's luminance, blurs it by the radius the slider asks for and puts back
// a share of what the blur took away — 1.9 × (0.5 + Detail) of it, which is Photoshop's strength,
// measured on photos — while Masking keeps that to real edges. Luminance noise reduction smooths the
// brightness of the flatter areas and leaves the textured ones; color noise reduction blurs the two
// color differences from brightness and puts them back, which takes the speckle off without touching
// what the picture's brightness says.

#include <QImage>

namespace comp {

struct RawDetailSettings {
    /// 0…100 sharpening, with the radius, the detail share and the masking that keeps it to edges.
    float sharpenAmount = 0.0f;
    float sharpenRadius = 25.0f;
    float sharpenDetail = 25.0f;
    float sharpenMasking = 0.0f;
    /// 0…100 luminance noise reduction, its detail preservation and its contrast.
    float noiseLuminance = 0.0f;
    float noiseLuminanceDetail = 50.0f;
    float noiseLuminanceContrast = 0.0f;
    /// 0…100 color noise reduction, its detail preservation and its smoothness.
    float noiseColor = 0.0f;
    float noiseColorDetail = 50.0f;
    float noiseColorSmoothness = 50.0f;
    /// Pixels here per layer pixel, so a preview matches the full-size render.
    double scale = 1.0;
};

/// Whether any of it would do anything.
bool rawDetailActive(const RawDetailSettings &settings);

/// The sharpening mask as a picture: how much edge strength a pixel has, which is what the Masking
/// slider thresholds — bright along edges, black on flat areas. This is the overlay the original
/// draws, not Photoshop own all-white-at-zero mask. Returns straight RGBA8888 pixels, the coverage
/// copied from the picture.
QImage sharpenMaskPreview(const QImage &pixels, const RawDetailSettings &settings);

/// Applies the noise reductions and the sharpening to premultiplied RGBA8888 pixels, in the order
/// Camera Raw runs them: luminance noise, color noise, then sharpening.
void applyRawDetail(QImage &pixels, const RawDetailSettings &settings);

} // namespace comp
