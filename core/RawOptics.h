#pragma once
//
// Camera Raw's Optics: the defringe sliders and the lens vignetting correction.
//
// Defringe pulls a hue range back toward the pixel's own luminance, which is what takes the purple or
// green fringe off an edge. The vignetting correction brightens the corners by a lens falloff fitted
// to the frame, through the same measured exposure tables the Exposure slider uses, so what it adds
// is Photoshop's own curve rather than an approximation of it.

#include <QImage>

namespace comp {

struct RawOpticsSettings {
    /// Defringe: how much of a hue range is pulled back to gray, and the range itself in degrees.
    float purpleAmount = 0.0f;
    float purpleHueLow = 270.0f;
    float purpleHueHigh = 310.0f;
    float greenAmount = 0.0f;
    float greenHueLow = 60.0f;
    float greenHueHigh = 120.0f;
    /// −100…100 brightening of the corners against the lens falloff, around `vignetteMidpoint`.
    float vignetteAmount = 0.0f;
    float vignetteMidpoint = 50.0f;
    /// The manual distortion slider, −100…100, as the Lens Correction filter has it.
    float manualDistortion = 0.0f;
    /// The lens profile: whether it is used, and how strongly it pushes its own distortion and
    /// vignetting (0…100 each, 100 meaning all of it).
    bool lensProfile = false;
    float profileDistortion = 100.0f;
    float profileVignetting = 100.0f;
    /// Whether the chromatic aberration shift runs, at the strength the original uses.
    bool removeChromaticAberration = false;
};

/// The radial distortion the optics pass hands to `lensDistortion`: the manual slider and the lens
/// profile's own amount, each scaled by the lens strength the original uses (0.35), added together.
double rawOpticsDistortionK(const RawOpticsSettings &settings);

/// The vignetting amount the pass works with: the slider plus the profile's share of the falloff.
double rawOpticsVignetteAmount(const RawOpticsSettings &settings);

/// Whether any of it would do anything.
bool rawOpticsActive(const RawOpticsSettings &settings);

/// Applies the distortion, the chromatic shift, the defringe and the vignetting correction to
/// premultiplied RGBA8888 pixels, in the order the original runs them.
void applyRawOptics(QImage &pixels, const RawOpticsSettings &settings);

/// The original's lens distortion: a radial scale about the middle with a bilinear read, so a
/// positive `k` pulls the corners in and a negative one pushes them out.
QImage lensDistortion(const QImage &pixels, double k);

/// The original's chromatic pass: each pixel takes its red from a little further out and its blue
/// from a little further in, growing with the distance from the middle.
void chromaticShift(QImage &pixels, double strength);

} // namespace comp
