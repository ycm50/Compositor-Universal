#pragma once
//
// Deep layers: 16-bit pixels in a document whose tools work at 8 bits.
//
// A deep layer keeps its pixels at 16 bits a channel (premultiplied RGBA, native-endian uint16) and
// carries a dithered 8-bit copy that the canvas, the thumbnails and every tool keep using. Edits
// that understand 16-bit pixels read the deep pixels and write new ones; paint goes over the
// 8-bit copy, and `flattened` folds those painted areas back into the 16-bit pixels without
// rounding the rest of the layer down.

#include "Adjustment.h"
#include "Filters.h"
#include "CompPackage.h"

#include <QImage>

#include <functional>

namespace comp {

/// True for an image already in the deep layout: premultiplied, 16 bits a channel.
bool isDeepImage(const QImage &image);

/// `image` in the deep layout, whatever it came in as.
QImage canonicalDeep(const QImage &image);

/// The layer's 8-bit copy, straight RGBA: rounded with fixed fine noise rather than straight down,
/// so smooth gradients don't come out in steps.
QImage ditheredFromDeep(const QImage &deep);

/// True for an HDR layer: half floats in extended sRGB, premultiplied.
bool isHdrImage(const QImage &image);

/// `image` in the HDR layout (`Format_RGBA16FPx4_Premultiplied`), whatever it came in as.
QImage canonicalHdr(const QImage &image);

/// The brightest color in an HDR layer, in the layer's own (extended sRGB) numbers: about 1.83 for
/// something four times white, and 1 for a layer that never went past white.
float hdrPeak(const QImage &hdr);

/// Exposure in linear light: `scale` and `offset` after decoding, `inverseGamma` as the last power.
void applyHdrExposure(QImage &hdr, float scale, float offset, float inverseGamma = 1.0f);

/// The same exposure as the dialog sets it, applied to an HDR layer over its whole range: the
/// highlights come down into view rather than having been clipped at white. False when there is
/// nothing to apply.
bool applyHdrExposure(QImage &hdr, const ExposureSettings &settings);

/// Brings a layer's half floats down to 16 bits, as Layer > Convert to 16 Bits does: values past
/// white become white, since 16 bits cannot hold them. The 8-bit copy is derived from the result and
/// the HDR pixels are dropped. False when the layer holds none.
bool hdrToSixteenBit(Project &project, const QUuid &id);

/// Levels on an HDR layer, composed the way the table is (each channel's range, then the RGB one) but
/// with the input left unclamped above the white point, so pulling white down dims a highlight in
/// proportion instead of clipping it. False when there is nothing to apply.
bool applyHdrLevels(QImage &hdr, const Adjustment &adjustment);

/// The document rendered for an HDR export: the layers composited in half floats, so what is past
/// white is kept rather than clipped, and the adjustments that understand the full range (Exposure,
/// Levels) applied over what is under them. Layers are drawn in stacking order with their placement,
/// opacity and a normal blend; a blend mode other than normal, and an adjustment that has no
/// full-range form, are named in `notes` because they come through on the 8-bit copy instead.
QImage renderForHdrExport(const Project &project, QStringList *notes = nullptr);

/// An HDR layer taken through an operation that only understands white, the way the original does it:
/// each pixel is brought inside white with the scale it was brought down by saved, the operation runs
/// on the premultiplied 8-bit result, and the scales go back on — so an ordinary filter or adjustment
/// works on an HDR layer without clipping its highlights. Nil when the operation returns nothing.
QImage hdrThroughOperation(const QImage &hdr, const std::function<QImage(const QImage &)> &operation);

/// Applies an adjustment to an HDR layer. Exposure and Levels have exact full-range forms and use
/// them; everything else goes through `hdrThroughOperation`, which keeps the highlights.
bool applyAdjustmentToHdr(const Adjustment &adjustment, QImage &hdr, const AdjustmentContext &context);

/// Levels on a 16-bit layer, evaluated for each pixel rather than through the 8-bit table: a smooth
/// ramp keeps its steps instead of collapsing onto the 256 the table has. False when there is
/// nothing to apply.
bool applyDeepLevels(QImage &deep, const Adjustment &adjustment);

/// The same for exposure, whose 8-bit form is a 256-entry table as well.
bool applyDeepExposure(QImage &deep, const ExposureSettings &settings);

/// Applies an adjustment to a 16-bit layer where a full-precision form exists (Levels, Exposure,
/// Curves, Gradient Map, Color Balance, Black & White, Grain). False for anything else, which the
/// caller handles the ordinary way.
bool applyAdjustmentToDeep(const Adjustment &adjustment, QImage &deep, const AdjustmentContext &context = {});

/// Filters at sixteen bits, so a deep layer keeps its depth through them rather than being filtered
/// at eight bits and folded back. The blurs and the noise have kernels at this depth; the kinds that
/// do not (the tonal and color ones, which are adjustments, and the geometric ones) return false and
/// leave the pixels alone.
bool applyFilterToDeep(FilterKind kind, QImage &deep, const FilterSettings &settings);

/// Grain at sixteen bits: the same noise field and midtone weighting as the kernel, in sixteen-bit
/// units, so the layer keeps finer variation than the eight-bit route could give it.
bool applyDeepGrain(QImage &deep, const Adjustment &adjustment, const AdjustmentContext &context);


/// The painted 16-bit layer made whole: where the 8-bit pixels (`painted`, the base with the
/// strokes over it) differ from the 8-bit base alone (`base`), paint went there and its value is
/// taken; everywhere else the deep pixels stay. Returns the deep pixels when paint covers nothing.
QImage flattenedDeep(const QImage &deep, const QImage &painted, const QImage &base);

/// The same for an HDR layer: where the stroke touched the pixels, the 8-bit paint is written in as
/// half floats, and everywhere else the layer keeps the highlights it had.
QImage flattenedHdr(const QImage &hdr, const QImage &painted, const QImage &base);

} // namespace comp
