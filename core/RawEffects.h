#pragma once
//
// Camera Raw's Effects and Grain.
//
// Texture and Clarity sharpen by different amounts of the same picture: the fine detail of a guided
// filter for Texture, the broad one for Clarity, both in proportion to the picture so a downscaled
// preview matches the full-size render. Dehaze takes the haze away against the picture's own haze
// color, Glow adds back what is above a threshold, Vignette darkens the corners fitted to the frame,
// and Grain lays seeded noise that stays put while the panel is open.

#include <QImage>

namespace comp {

struct RawEffectSettings {
    /// −100…100: Texture and Clarity sharpen the fine and the broad detail, Dehaze removes haze.
    float texture = 0.0f;
    float clarity = 0.0f;
    float dehaze = 0.0f;
    /// 0…100 and up; `glowStyle` is 0 soft, 1 rich, 2 halation whose fringe is red.
    float glow = 0.0f;
    int glowStyle = 0;
    float glowRange = 0.0f;
    float glowSpread = 0.0f;
    float glowWarmth = 0.0f;
    /// −100…100 around `vignetteMidpoint`, with the shape, feather and highlight behaviour beside it.
    float vignette = 0.0f;
    float vignetteMidpoint = 50.0f;
    float vignetteRoundness = 0.0f;
    float vignetteFeather = 50.0f;
    float vignetteHighlights = 0.0f;
    int vignetteStyle = 0; ///< 0 Highlight Priority, 1 Color Priority, 2 Paint Overlay
    /// 0…100 by `grainSize` and `grainRoughness`; the seed keeps the pattern still.
    float grainAmount = 0.0f;
    float grainSize = 25.0f;
    float grainRoughness = 50.0f;
    quint32 grainSeed = 0;
    /// Pixels here per layer pixel, so a preview matches the full-size render.
    double scale = 1.0;
};

/// Whether any effect would do anything at all.
bool rawEffectsActive(const RawEffectSettings &settings);

/// Applies the effects and the grain to premultiplied RGBA8888 pixels, in the order Camera Raw does:
/// Texture and Clarity, Dehaze, Glow, Vignette, then Grain.
void applyRawEffects(QImage &pixels, const RawEffectSettings &settings);

} // namespace comp
