#pragma once
//
// Geometry: the perspective and affine warp the develop sheet applies to the whole picture.
//
// The original hands four corners to Core Image's perspective transform. This build computes the same
// four corners, solves the homography between them and the picture's own rectangle, and resamples with
// it — a projective map, so straight lines stay straight the way Perspective wants. Rotation is one
// corner set rather than a separate pass, which is how the original folds them together.
//
// Not ported from the original's Geometry: Upright, the guided lines, and the manual distortion slider
// (they need the guided-fit solver rather than the corners).

#include <QImage>
#include <QPointF>
#include <QRectF>

#include <vector>

namespace comp {

enum class RawProjection { Perspective, Rectilinear };

/// Upright has only two modes in the original: off, and guided by lines the person draws.
enum class RawUpright { Off, Guided };

/// A guide line in normalized picture coordinates, 0…1, y measured up from the bottom, as the
/// original stores them.
struct RawGeometryGuide {
    double startX = 0;
    double startY = 0;
    double endX = 0;
    double endY = 0;
    /// How long the line is, in normalized units, which is what decides whether it counts.
    double length() const;
};

/// The corrections the guides stand for, which are added to the sliders when Upright is Guided: the
/// first line straightens, and a second one tips the perspective one way or the other.
struct GeometryCorrections {
    double vertical = 0.0;
    double horizontal = 0.0;
    double rotate = 0.0;
};

/// What the guides ask for on their own; a line shorter than the original's threshold counts as none.
GeometryCorrections guidedCorrections(const std::vector<RawGeometryGuide> &guides);

struct RawGeometrySettings {
    RawProjection projection = RawProjection::Perspective;
    /// Vertical and horizontal perspective, −100…100.
    float vertical = 0.0f;
    float horizontal = 0.0f;
    /// Straightening, −45…45 degrees.
    float rotate = 0.0f;
    /// Aspect and zoom, −100…100.
    float aspect = 0.0f;
    float scale = 0.0f;
    /// Shifting the frame, −100…100.
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    /// Trimming the empty edges the warp leaves, then scaling back to the original size.
    bool constrainCrop = false;
    /// Upright, and the lines it reads.
    RawUpright upright = RawUpright::Off;
    std::vector<RawGeometryGuide> guides;
};

/// The corrections actually used: the sliders, plus what the guides ask for when Upright is Guided.
GeometryCorrections effectiveCorrections(const RawGeometrySettings &settings);

/// Whether the settings would move the picture at all.
bool rawGeometryActive(const RawGeometrySettings &settings);

/// The picture through the warp. The result has the picture's own size; what the warp moved out of
/// frame is transparent, and what it left empty is transparent too.
QImage applyRawGeometry(const QImage &image, const RawGeometrySettings &settings);

/// Free Transform: the four corners the picture's own corners are dragged to, in the order the
/// original's handles run round the picture — top left, top right, bottom right, bottom left.
///
/// The points are pixel corners in the destination frame, not pixel centers: the untouched picture
/// covers (0, 0) to (width, height), so (width / 2, height / 2) is the middle of the frame and
/// (0, height) is its bottom left corner. y runs down from the top, as it does everywhere in this
/// build. The order is what tells a flip from a quarter turn, so it is part of the contract.
struct FreeTransformCorners {
    QPointF topLeft;
    QPointF topRight;
    QPointF bottomRight;
    QPointF bottomLeft;
};

/// How the free transform reads the source when it resamples. Bilinear is the filter the camera raw
/// warp uses, so it stays the default and every existing caller keeps the picture it already had.
/// Bicubic is the optional filter the original's warp kernel offers beside it: it keeps more detail
/// and can ring past the source's own values, so its overshoot is clamped into the channel range.
enum class WarpSampling { Bilinear, Bicubic };

/// The picture warped so that its four corners land on `corners`, at the picture's own size. The map
/// is projective — a homography from the unit square onto the quad — so straight lines stay straight
/// and the four sides of the picture become the four sides of the quad. Each destination pixel is
/// sampled from the source with the requested filter, bilinear by default, and the half pixel
/// convention is the same in both: pixel i covers i to i + 1, and the first and last sample stand on
/// the edge of the picture. Whatever the quad does not cover is transparent, and so is anything the
/// sampling finds outside the source. A picture that is not warped at all comes back unchanged under
/// either filter, down to the pixel.
///
/// The area limit is checked in qint64, so a picture too large to hold cannot overflow its way past
/// it; past the hundred million pixels the PSD reader also allows, there is no image and the result
/// is null.
///
/// A corner set with no area, or with three corners in line, describes no warp: the call returns a
/// null image rather than inventing one. Returning null rather than the source keeps a broken drag
/// from being mistaken for an untouched picture. A null source gives a null image for the same
/// reason.
QImage applyFreeTransform(const QImage &image, const FreeTransformCorners &corners,
                          WarpSampling sampling = WarpSampling::Bilinear);

/// A crop taken at an arbitrary angle. The picture is rotated about its own centre by
/// `angleDegrees` (clockwise on screen) and the axis aligned `rect` is cut out of it; at 0 degrees
/// this is exactly `image.copy(rect.toAlignedRect())`.
QImage rotatedCrop(const QImage &image, const QRectF &rect, double angleDegrees);
/// The rectangle a marquee drag covers. Corner to corner by default; with `fromCenter` the anchor
/// stays the middle and the drag pulls all four sides out equally, which is what holding Alt does
/// while dragging a selection or a crop.
QRectF marqueeRect(const QPointF &anchor, const QPointF &current, bool fromCenter);

} // namespace comp
