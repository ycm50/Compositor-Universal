#pragma once
#include <stddef.h>
#include <stdint.h>
//
// 16-bit layers kept through 8-bit operations.
//
// Each color gets an 8-bit `low` a little below it (0 to 2 steps, rounded the way the dither rounds,
// so where a band would start falls at random and comes out as fine noise). An 8-bit operation runs
// on `low`, and on `low` one, two and four steps up, and the 16-bit result is read off between
// them by where the color lies above `low`:
//
// - where one step changes the result by two or more (the operation stretches tones), the color
//   lies between the steps: exact wherever the operation is straight across one step, sharp bends
//   included;
// - where it changes it by one or nothing (the operation holds or compresses tones), its 8-bit
//   results say too little across one step, so the slope is read across four instead.
//
// An operation whose channels mix steps each input channel on its own and adds up how each moves
// each output: ten runs rather than four.
//
// All buffers are premultiplied RGBA. 16-bit ones are native-endian uint16, four to a pixel; 8-bit
// ones are four bytes to a pixel. Strides are in bytes. Alpha is carried at 8 bits (it is coverage),
// so all the runs share it.

#ifdef __cplusplus
extern "C" {
#endif

/// The 8-bit image `step` steps above a 16-bit image low (0 for low itself), kept within alpha: in
/// every color channel, or with `channel` 0-2 only in that one (-1 for all).
void deep_split(const uint16_t *deep, size_t deepStride, uint8_t *out, size_t stride, size_t width,
                size_t height, int step, int channel);

/// The 16-bit result built from an operation results on low and one, two and four steps up
/// (`deep_split` with steps 0, 1, 2 and 4). Without `mixes`, only the first of each three is read,
/// stepped in every channel; with it, the three are red, green and blue stepped alone.
void deep_merge(const uint16_t *deep, size_t deepStride, const uint8_t *lowResult,
                const uint8_t *const nearResults[3], const uint8_t *const midResults[3],
                const uint8_t *const farResults[3], size_t stride, uint16_t *out, size_t outStride,
                size_t width, size_t height, int mixes);

/// A painted 16-bit layer made whole: where the 8-bit pixels (`painted`, the base with the strokes
/// over it) differ from the 8-bit base alone (`base`), paint went there and its value is taken;
/// everywhere else the 16-bit pixels in `deep` stay.
void deep_take_painted(uint16_t *deep, size_t deepStride, const uint8_t *painted, const uint8_t *base,
                       size_t stride, size_t width, size_t height);

/// A clipping stack surface at 16 bits: saves each pixel alpha into `alpha` (`width` values a row)
/// and makes the colors opaque, so the layers clipped to it blend at full coverage;
/// `deep_restore_alpha` puts the alpha back.
void deep_extract_alpha(uint16_t *rgba, size_t stride, uint16_t *alpha, size_t width, size_t height);
void deep_restore_alpha(uint16_t *rgba, size_t stride, const uint16_t *alpha, size_t width, size_t height);

/// A color lookup at 16 bits: `cube` is dimension^3 RGBA floats, red fastest, as a color cube.
/// Operations whose channels mix go this way rather than through the three runs.
void deep_cube_apply(uint16_t *pixels, size_t stride, size_t width, size_t height, const float *cube,
                     int dimension);
// --- HDR layers ---------------------------------------------------------------------
//
// An HDR layer keeps half floats in extended sRGB: the same premultiplied RGBA layout, but each
// value is an IEEE 754 binary16 that may run past 1 (and below 0) on the way in and out of the
// linear operations. The 8-bit copy is made the same way as for a 16-bit layer, by rounding with
// noise, so nothing here needs it to be a displayable image first.

/// The half float at `bits`, and a value as half float bits (portable: no half type to lean on).
float deep_half_value(uint16_t bits);
uint16_t deep_half_bits(float value);

/// The brightest color in `pixels`, as a straight (unpremultiplied) linear value, 0 when empty.
float deep_half_peak(const uint16_t *pixels, size_t stride, size_t width, size_t height);

/// An HDR layer scaled down into 16-bit premultiplied RGBA (`out`), with each pixel's scale saved in
/// `scales` (`width` a row) so `deep_hdr_restore` can put it back after an 8-bit operation.
void deep_hdr_normalize(const uint16_t *hdr, size_t hdrStride, uint16_t *out, size_t outStride,
                        float *scales, size_t width, size_t height);

/// The normalized pixels scaled back up by their saved scales, into an HDR layer.
void deep_hdr_restore(const uint16_t *normal, size_t normalStride, const float *scales, uint16_t *hdr,
                      size_t hdrStride, size_t width, size_t height);

/// Exposure in linear light: scale and offset applied after decoding, gamma after re-encoding.
void deep_hdr_exposure(uint16_t *hdr, size_t stride, size_t width, size_t height, float scale,
                       float offset, float inverseGamma);

/// HDR painted pixels: as `deep_take_painted`, but the paint is written as half floats.
void deep_take_painted_hdr(uint16_t *hdr, size_t hdrStride, const uint8_t *painted, const uint8_t *base,
                           size_t stride, size_t width, size_t height);

/// Clipping stack alpha at half floats: saved as floats and made opaque, then restored.
void deep_extract_alpha_hdr(uint16_t *rgba, size_t stride, float *alpha, size_t width, size_t height);
void deep_restore_alpha_hdr(uint16_t *rgba, size_t stride, const float *alpha, size_t width, size_t height);

#ifdef __cplusplus
}
#endif
