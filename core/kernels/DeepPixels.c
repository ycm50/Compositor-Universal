#include "DeepPixels.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// The original runs these over row bands at once with a dispatch block. A serial loop over every row
// does the same arithmetic in the same order per pixel, so the results are identical.

static inline long deep_alpha8(uint16_t alpha)
{
    return lroundf((float)alpha * (255.0f / 65535.0f));
}

// A fixed noise for each pixel and channel, 0 up to 1, the same in every run so they all start from
// the same low.
static inline float deep_noise(size_t x, size_t y, int channel)
{
    uint32_t h = (uint32_t)x * 0x9E3779B1u ^ (uint32_t)y * 0x85EBCA77u ^ (uint32_t)(channel + 1) * 0xC2B2AE3Du;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return (float)(h >> 8) / (float)(1u << 24);
}

// A channel low: a step below its 8-bit value rounded as the dither rounds, kept within the pixel
// alpha (premultiplied colors never pass it).
static inline long deep_low(uint16_t value, long alpha, size_t x, size_t y, int channel)
{
    long low = (long)floorf((float)value * (255.0f / 65535.0f) + deep_noise(x, y, channel)) - 1;
    return low < 0 ? 0 : low > alpha ? alpha : low;
}

// How far the color is above low, in 8-bit steps: 0 up to 2.
static inline float deep_past(uint16_t value, long low)
{
    return fminf(2, fmaxf(0, (float)value * (255.0f / 65535.0f) - (float)low));
}

typedef struct {
    float change;
    float offset;
    int fitted;
} DeepChange;

// How an input channel moves an output one, from the runs with it at low (l), one, two and four
// steps up (s1, s2, s4), the color past steps above low, and the steps alpha left room for (room).
static inline DeepChange deep_change(float l, float s1, float s2, float s4, float past, long room)
{
    DeepChange none = { 0, 0, 0 };
    DeepChange steps;
    DeepChange fit;
    float mean, slope, start, off;
    if (room <= 0)
        return none;
    steps.change = room == 1 || past < 1 ? (s1 - l) * fminf(past, 1) : (s1 - l) + (s2 - s1) * (past - 1);
    steps.offset = 0;
    steps.fitted = 0;
    // Too near alpha for the far runs: the steps there are.
    if (room < 4)
        return steps;
    // Least squares through (0, l), (1, s1), (2, s2), (4, s4): the steps mean is 1.75, spread 8.75.
    mean = (l + s1 + s2 + s4) / 4;
    slope = (-1.75f * l - 0.75f * s1 + 0.25f * s2 + 2.25f * s4) / 8.75f;
    start = mean - slope * 1.75f;
    // A run more than a step off the line (8-bit rounding and wobble stay under one) is a bend.
    off = fmaxf(fmaxf(fabsf(l - start), fabsf(s1 - start - slope)),
                fmaxf(fabsf(s2 - start - 2 * slope), fabsf(s4 - start - 4 * slope)));
    if (off > 1)
        return steps;
    fit.change = slope * past;
    fit.offset = start - l;
    fit.fitted = 1;
    return fit;
}

void deep_split(const uint16_t *deep, size_t deepStride, uint8_t *out, size_t stride, size_t width,
                size_t height, int step, int channel)
{
    size_t y;
    for (y = 0; y < height; ++y) {
        const uint16_t *in = (const uint16_t *)((const uint8_t *)deep + y * deepStride);
        uint8_t *o = out + y * stride;
        size_t x;
        for (x = 0; x < width; ++x) {
            const uint16_t *p = in + x * 4;
            long alpha = deep_alpha8(p[3]);
            int c;
            for (c = 0; c < 3; ++c) {
                long value = deep_low(p[c], alpha, x, y, c) + (channel < 0 || channel == c ? step : 0);
                o[x * 4 + c] = (uint8_t)(value > alpha ? alpha : value);
            }
            o[x * 4 + 3] = (uint8_t)alpha;
        }
    }
}

void deep_merge(const uint16_t *deep, size_t deepStride, const uint8_t *lowResult,
                const uint8_t *const nearResults[3], const uint8_t *const midResults[3],
                const uint8_t *const farResults[3], size_t stride, uint16_t *out, size_t outStride,
                size_t width, size_t height, int mixes)
{
    size_t y;
    for (y = 0; y < height; ++y) {
        const uint16_t *in = (const uint16_t *)((const uint8_t *)deep + y * deepStride);
        const uint8_t *lo = lowResult + y * stride;
        uint16_t *o = (uint16_t *)((uint8_t *)out + y * outStride);
        size_t x;
        for (x = 0; x < width; ++x) {
            const uint16_t *p = in + x * 4;
            long alpha = deep_alpha8(p[3]);
            float outAlpha = (float)lo[x * 4 + 3] * 257.0f;
            float past[3];
            long room[3];
            size_t i = y * stride + x * 4;
            int k, c;
            for (k = 0; k < 3; ++k) {
                long low = deep_low(p[k], alpha, x, y, k);
                past[k] = deep_past(p[k], low);
                room[k] = alpha - low;
            }
            for (c = 0; c < 3; ++c) {
                float l = lo[x * 4 + c], value = l, offset = 0;
                int fits = 0;
                float scaled;
                for (k = mixes ? 0 : c; k < (mixes ? 3 : c + 1); ++k) {
                    int r = mixes ? k : 0;
                    DeepChange change = deep_change(l, nearResults[r][i + c], midResults[r][i + c],
                                                    farResults[r][i + c], past[k], room[k]);
                    value += change.change;
                    if (change.fitted) {
                        offset += change.offset;
                        fits += 1;
                    }
                }
                if (fits)
                    value += offset / (float)fits;
                scaled = value * 257.0f;
                o[x * 4 + c] = (uint16_t)lroundf(scaled < 0 ? 0 : scaled > outAlpha ? outAlpha : scaled);
            }
            o[x * 4 + 3] = (uint16_t)lroundf(outAlpha);
        }
    }
}

void deep_take_painted(uint16_t *deep, size_t deepStride, const uint8_t *painted, const uint8_t *base,
                       size_t stride, size_t width, size_t height)
{
    size_t y;
    for (y = 0; y < height; ++y) {
        uint16_t *d = (uint16_t *)((uint8_t *)deep + y * deepStride);
        const uint8_t *p = painted + y * stride, *b = base + y * stride;
        size_t x;
        for (x = 0; x < width * 4; x += 4) {
            int c;
            if (p[x] == b[x] && p[x + 1] == b[x + 1] && p[x + 2] == b[x + 2] && p[x + 3] == b[x + 3])
                continue;
            for (c = 0; c < 4; ++c)
                d[x + c] = (uint16_t)(p[x + c] * 257);
        }
    }
}

void deep_extract_alpha(uint16_t *rgba, size_t stride, uint16_t *alpha, size_t width, size_t height)
{
    size_t y;
    for (y = 0; y < height; ++y) {
        uint16_t *p = (uint16_t *)((uint8_t *)rgba + y * stride);
        size_t x;
        for (x = 0; x < width; ++x, p += 4) {
            uint32_t a = p[3];
            int c;
            alpha[y * width + x] = (uint16_t)a;
            for (c = 0; c < 3; ++c) {
                uint32_t v = a ? (p[c] * 65535u + a / 2) / a : 0;
                p[c] = (uint16_t)(v > 65535 ? 65535 : v);
            }
            p[3] = 65535;
        }
    }
}

void deep_restore_alpha(uint16_t *rgba, size_t stride, const uint16_t *alpha, size_t width, size_t height)
{
    size_t y;
    for (y = 0; y < height; ++y) {
        uint16_t *p = (uint16_t *)((uint8_t *)rgba + y * stride);
        size_t x;
        for (x = 0; x < width; ++x, p += 4) {
            uint32_t a = alpha[y * width + x];
            int c;
            for (c = 0; c < 3; ++c)
                p[c] = (uint16_t)((p[c] * a + 32767u) / 65535u);
            p[3] = (uint16_t)a;
        }
    }
}

void deep_cube_apply(uint16_t *pixels, size_t stride, size_t width, size_t height, const float *cube,
                     int dimension)
{
    const float scale = (dimension - 1) / 65535.0f;
    const size_t dy = (size_t)dimension, dz = (size_t)dimension * (size_t)dimension;
    const size_t sx = 4, sy = dy * 4, sz = dz * 4;
    size_t y;
    for (y = 0; y < height; ++y) {
        uint16_t *p = (uint16_t *)((uint8_t *)pixels + y * stride);
        size_t x;
        for (x = 0; x < width; ++x, p += 4) {
            float alpha = p[3];
            float fraction[3];
            int lo[3];
            const float *base;
            int channel;
            if (!alpha)
                continue;
            for (channel = 0; channel < 3; ++channel) {
                float position = fminf(65535, p[channel] * 65535.0f / alpha) * scale;
                lo[channel] = (int)position;
                if (lo[channel] > dimension - 2)
                    lo[channel] = dimension - 2;
                fraction[channel] = position - lo[channel];
            }
            base = cube + ((size_t)lo[0] + (size_t)lo[1] * dy + (size_t)lo[2] * dz) * 4;
            for (channel = 0; channel < 3; ++channel) {
                const float *c = base + channel;
                float x00 = c[0] + (c[sx] - c[0]) * fraction[0];
                float x10 = c[sy] + (c[sy + sx] - c[sy]) * fraction[0];
                float x01 = c[sz] + (c[sz + sx] - c[sz]) * fraction[0];
                float x11 = c[sz + sy] + (c[sz + sy + sx] - c[sz + sy]) * fraction[0];
                float y0 = x00 + (x10 - x00) * fraction[1];
                float y1 = x01 + (x11 - x01) * fraction[1];
                float result = y0 + (y1 - y0) * fraction[2];
                p[channel] = (uint16_t)fminf(alpha, fmaxf(0, roundf(result * alpha)));
            }
        }
    }
}

// --- HDR layers ---------------------------------------------------------------------

// A half float's value (IEEE 754 binary16), portably: Intel builds have no half type to lean on.
static inline float deep_half(uint16_t bits)
{
    uint32_t sign = (uint32_t)(bits >> 15) << 31, exponent = (bits >> 10) & 0x1f, mantissa = bits & 0x3ff;
    union {
        uint32_t u;
        float f;
    } out;
    if (exponent == 0) {
        // Zero or subnormal: mantissa x 2^-24.
        float value = (float)mantissa * (1.0f / 16777216.0f);
        return sign ? -value : value;
    }
    if (exponent == 31)
        out.u = sign | 0x7f800000u | (mantissa << 13);
    else
        out.u = sign | ((exponent + 112) << 23) | (mantissa << 13);
    return out.f;
}

float deep_half_value(uint16_t bits)
{
    return deep_half(bits);
}

// A float as a half float's bits (IEEE 754 binary16, rounded to nearest), portably.
static inline uint16_t deep_to_half(float value)
{
    union {
        float f;
        uint32_t u;
    } in = { value };
    uint32_t sign = (in.u >> 16) & 0x8000, exponent = (in.u >> 23) & 0xff, mantissa = in.u & 0x7fffff;
    int e;
    uint32_t half, rest;
    if (exponent == 0xff)
        return (uint16_t)(sign | 0x7c00 | (mantissa ? 0x200 : 0));
    e = (int)exponent - 127 + 15;
    if (e >= 31)
        return (uint16_t)(sign | 0x7c00);
    if (e <= 0) {
        // Subnormal or zero.
        uint32_t shift, halfway;
        if (e < -10)
            return (uint16_t)sign;
        mantissa |= 0x800000;
        shift = (uint32_t)(14 - e);
        half = mantissa >> shift;
        rest = mantissa & ((1u << shift) - 1);
        halfway = 1u << (shift - 1);
        if (rest > halfway || (rest == halfway && (half & 1)))
            half += 1;
        return (uint16_t)(sign | half);
    }
    half = sign | ((uint32_t)e << 10) | (mantissa >> 13);
    rest = mantissa & 0x1fff;
    if (rest > 0x1000 || (rest == 0x1000 && (half & 1)))
        half += 1;
    return (uint16_t)half;
}
uint16_t deep_half_bits(float value)
{
    return deep_to_half(value);
}

float deep_half_peak(const uint16_t *pixels, size_t stride, size_t width, size_t height)
{
    float peak = 0;
    size_t y;
    for (y = 0; y < height; ++y) {
        const uint16_t *row = (const uint16_t *)((const uint8_t *)pixels + y * stride);
        size_t x;
        for (x = 0; x < width; ++x) {
            const uint16_t *p = row + x * 4;
            float alpha = deep_half(p[3]);
            int c;
            if (!(alpha > 0))
                continue;
            for (c = 0; c < 3; ++c) {
                float value = deep_half(p[c]) / alpha;
                if (value > peak && value < INFINITY)
                    peak = value;
            }
        }
    }
    return peak;
}

void deep_hdr_normalize(const uint16_t *hdr, size_t hdrStride, uint16_t *out, size_t outStride,
                        float *scales, size_t width, size_t height)
{
    size_t y;
    for (y = 0; y < height; ++y) {
        const uint16_t *in = (const uint16_t *)((const uint8_t *)hdr + y * hdrStride);
        uint16_t *o = (uint16_t *)((uint8_t *)out + y * outStride);
        size_t x;
        for (x = 0; x < width; ++x) {
            const uint16_t *p = in + x * 4;
            float alpha = fminf(1, fmaxf(0, deep_half(p[3]))), color[3], brightest = 0, scale;
            int c;
            for (c = 0; c < 3; ++c) {
                color[c] = alpha > 0 ? fmaxf(0, deep_half(p[c]) / alpha) : 0;
                if (color[c] > brightest && color[c] < INFINITY)
                    brightest = color[c];
            }
            scale = brightest > 1 ? brightest : 1;
            scales[y * width + x] = scale;
            for (c = 0; c < 3; ++c)
                o[x * 4 + c] = (uint16_t)lroundf(fminf(1, color[c] / scale) * alpha * 65535.0f);
            o[x * 4 + 3] = (uint16_t)lroundf(alpha * 65535.0f);
        }
    }
}

void deep_hdr_restore(const uint16_t *normal, size_t normalStride, const float *scales, uint16_t *hdr,
                      size_t hdrStride, size_t width, size_t height)
{
    size_t y;
    for (y = 0; y < height; ++y) {
        const uint16_t *in = (const uint16_t *)((const uint8_t *)normal + y * normalStride);
        uint16_t *o = (uint16_t *)((uint8_t *)hdr + y * hdrStride);
        size_t x;
        for (x = 0; x < width; ++x) {
            const uint16_t *p = in + x * 4;
            // Premultiplied colors scale with their alpha: the brightness factor applies to them as they are.
            float scale = scales[y * width + x];
            int c;
            for (c = 0; c < 3; ++c)
                o[x * 4 + c] = deep_to_half((float)p[c] / 65535.0f * scale);
            o[x * 4 + 3] = deep_to_half((float)p[3] / 65535.0f);
        }
    }
}

// sRGB's curve, carried on past white (and mirrored below black) as extended sRGB does.
static inline float deep_linear(float encoded)
{
    float magnitude = fabsf(encoded);
    float linear = magnitude <= 0.04045f ? magnitude / 12.92f : powf((magnitude + 0.055f) / 1.055f, 2.4f);
    return encoded < 0 ? -linear : linear;
}

static inline float deep_encoded(float linear)
{
    float magnitude = fabsf(linear);
    float encoded = magnitude <= 0.0031308f ? magnitude * 12.92f : 1.055f * powf(magnitude, 1 / 2.4f) - 0.055f;
    return linear < 0 ? -encoded : encoded;
}

void deep_hdr_exposure(uint16_t *hdr, size_t stride, size_t width, size_t height, float scale,
                       float offset, float inverseGamma)
{
    size_t y;
    for (y = 0; y < height; ++y) {
        uint16_t *p = (uint16_t *)((uint8_t *)hdr + y * stride);
        size_t x;
        for (x = 0; x < width; ++x, p += 4) {
            float alpha = deep_half(p[3]);
            int c;
            if (!(alpha > 0))
                continue;
            for (c = 0; c < 3; ++c) {
                float linear = fmaxf(0, deep_linear(deep_half(p[c]) / alpha) * scale + offset);
                p[c] = deep_to_half(deep_encoded(powf(linear, inverseGamma)) * alpha);
            }
        }
    }
}

void deep_take_painted_hdr(uint16_t *hdr, size_t hdrStride, const uint8_t *painted, const uint8_t *base,
                           size_t stride, size_t width, size_t height)
{
    size_t y;
    for (y = 0; y < height; ++y) {
        uint16_t *d = (uint16_t *)((uint8_t *)hdr + y * hdrStride);
        const uint8_t *p = painted + y * stride, *b = base + y * stride;
        size_t x;
        for (x = 0; x < width * 4; x += 4) {
            int c;
            if (p[x] == b[x] && p[x + 1] == b[x + 1] && p[x + 2] == b[x + 2] && p[x + 3] == b[x + 3])
                continue;
            for (c = 0; c < 4; ++c)
                d[x + c] = deep_to_half((float)p[x + c] / 255.0f);
        }
    }
}

void deep_extract_alpha_hdr(uint16_t *rgba, size_t stride, float *alpha, size_t width, size_t height)
{
    size_t y;
    for (y = 0; y < height; ++y) {
        uint16_t *p = (uint16_t *)((uint8_t *)rgba + y * stride);
        size_t x;
        for (x = 0; x < width; ++x, p += 4) {
            float a = deep_half(p[3]);
            int c;
            alpha[y * width + x] = a;
            for (c = 0; c < 3; ++c)
                p[c] = deep_to_half(a > 0 ? deep_half(p[c]) / a : 0);
            p[3] = deep_to_half(1);
        }
    }
}

void deep_restore_alpha_hdr(uint16_t *rgba, size_t stride, const float *alpha, size_t width, size_t height)
{
    size_t y;
    for (y = 0; y < height; ++y) {
        uint16_t *p = (uint16_t *)((uint8_t *)rgba + y * stride);
        size_t x;
        for (x = 0; x < width; ++x, p += 4) {
            float a = alpha[y * width + x];
            int c;
            for (c = 0; c < 3; ++c)
                p[c] = deep_to_half(deep_half(p[c]) * a);
            p[3] = deep_to_half(a);
        }
    }
}
