#ifndef ADJUST_PIXELS_H
#define ADJUST_PIXELS_H
//
// The adjustment kernels the original app ships, carried over so results match it exactly.
// All of them work on premultiplied RGBA bytes (four per pixel) and keep alpha.

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Gradient Map: each pixel's luminance picks a color from `table` (256 × 3 straight sRGB
/// bytes, darkest first).
void adjust_gradient_map(uint8_t *rgba, size_t width, size_t height, size_t stride, const uint8_t *table);

/// Film grain: brightness noise, strongest in the midtones, fixed in document space.
void adjust_grain(uint8_t *rgba, size_t width, size_t height, size_t stride, double amount, double size,
                  double roughness, uint32_t seed, double originX, double originY, double unitsPerPixel);

/// Clamps premultiplied colors back within their alpha, after a filter that rings.
void rgba_clamp_premultiplied(uint8_t *rgba, size_t count);

/// Black & White: six weights in the order red, yellow, green, cyan, blue, magenta, as fractions.
void adjust_black_white(uint8_t *rgba, size_t width, size_t height, size_t stride, const float *weights,
                        int tint, double tintHue, double tintSaturation);

/// Color Balance: three floats each — cyan/red, magenta/green, yellow/blue — from -1 to 1.
void adjust_color_balance(uint8_t *rgba, size_t width, size_t height, size_t stride, const float *shadows,
                          const float *midtones, const float *highlights, int preserveLuminosity);

/// Filter › Tonal Contrast: detail at `amount` percent, balanced across shadows, midtones and
/// highlights (each -100…100), against the blurred copy the caller passes in.
void adjust_tonal_contrast(uint8_t *rgba, const uint8_t *blurred, size_t width, size_t height,
                           size_t stride, size_t blurredStride, double amount,
                           double shadows, double midtones, double highlights);

#ifdef __cplusplus
}
#endif

#endif
