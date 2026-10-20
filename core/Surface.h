#pragma once
//
// Pixel surfaces, and the one place the two alpha conventions meet.
//
// The document is composited in straight (non-premultiplied) alpha, because Photoshop's
// blend modes are defined on straight colors. QPainter, on the other hand, paints into
// premultiplied surfaces. So a layer is painted premultiplied and the blender divides the
// alpha back out per pixel; the canvas itself is never touched by QPainter.

#include <QImage>
#include <QSize>

#include <functional>

namespace comp {

/// A transparent document-sized surface, straight alpha (QImage::Format_RGBA8888).
QImage makeStraightImage(QSize size);

/// A transparent surface for QPainter, premultiplied alpha, half-transparent pixels kept
/// at full precision until they are converted.
QImage makePremultipliedImage(QSize size);

/// Whitens every pixel of a premultiplied surface to full-on, keeping its alpha. Used for
/// coverage: what a layer shows, whatever color it shows it in.
QImage whitenPremultiplied(const QImage &image);

QImage toStraight(const QImage &premultiplied);
QImage toPremultiplied(const QImage &straight);

/// 8-bit straight RGBA widened to 16 bits a channel, each byte repeated exactly (x * 257), so
/// a 16-bit export holds the same values at higher precision rather than inventing any.
QImage to16BitStraight(const QImage &straightRGBA8888);

/// What a premultiplied surface covers, as 8-bit gray (255 = opaque).
QImage coverageFromAlpha(const QImage &premultiplied);

/// Multiplies a premultiplied surface's four channels by `coverage` (8-bit gray, the same
/// size): the raster mask, a folder mask and a clipping mask all arrive this way.
void multiplyAlphaInPlace(QImage &premultiplied, const QImage &coverage);

/// Runs `body` over [y0, y1) row ranges on all cores. Regions are disjoint, so results do
/// not depend on the thread count.
void parallelForRows(int height, const std::function<void(int y0, int y1)> &body);

/// 8-bit gray coverage helpers: what selections and feathering are made of.
QImage blurGray(const QImage &coverage, double sigma);
/// The largest (or smallest) value within a square `reach`, in two sliding-window passes.
QImage growGray(const QImage &coverage, int reach);
QImage shrinkGray(const QImage &coverage, int reach);

} // namespace comp
