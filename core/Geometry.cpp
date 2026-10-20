#include "Geometry.h"

#include "GpuCanvas.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace comp {
namespace {

struct Point {
    double x = 0, y = 0;
};

/// The homography that sends the four `from` points to the four `to` points, as a 3 by 3 row-major
/// matrix with the last entry fixed at one. Solves the eight equations with Gaussian elimination;
/// returns false when the points are degenerate (a collapsed corner set), leaving `matrix` alone.
bool solveHomography(const std::array<Point, 4> &from, const std::array<Point, 4> &to, double matrix[9])
{
    double rows[8][9] = {};
    for (int index = 0; index < 4; ++index) {
        const double x = from[index].x, y = from[index].y;
        const double u = to[index].x, v = to[index].y;
        // u = (a x + b y + c) / (g x + h y + 1), and the same for v.
        rows[index * 2][0] = x;
        rows[index * 2][1] = y;
        rows[index * 2][2] = 1;
        rows[index * 2][6] = -x * u;
        rows[index * 2][7] = -y * u;
        rows[index * 2][8] = u;
        rows[index * 2 + 1][3] = x;
        rows[index * 2 + 1][4] = y;
        rows[index * 2 + 1][5] = 1;
        rows[index * 2 + 1][6] = -x * v;
        rows[index * 2 + 1][7] = -y * v;
        rows[index * 2 + 1][8] = v;
    }
    for (int column = 0; column < 8; ++column) {
        int pivot = column;
        for (int row = column + 1; row < 8; ++row) {
            if (std::abs(rows[row][column]) > std::abs(rows[pivot][column]))
                pivot = row;
        }
        if (std::abs(rows[pivot][column]) < 1e-12)
            return false;
        if (pivot != column) {
            for (int entry = column; entry < 9; ++entry)
                std::swap(rows[pivot][entry], rows[column][entry]);
        }
        const double scale = rows[column][column];
        for (int entry = column; entry < 9; ++entry)
            rows[column][entry] /= scale;
        for (int row = 0; row < 8; ++row) {
            if (row == column || rows[row][column] == 0)
                continue;
            const double factor = rows[row][column];
            for (int entry = column; entry < 9; ++entry)
                rows[row][entry] -= factor * rows[column][entry];
        }
    }
    for (int index = 0; index < 8; ++index)
        matrix[index] = rows[index][8];
    matrix[8] = 1.0;
    return true;
}

double clampSetting(double value, double low, double high)
{
    return std::clamp(value, low, high);
}

/// Bilinear sample of an RGBA8888 picture at a point in corner coordinates, where pixel i covers i
/// to i + 1. Returns false when the point falls outside the picture, leaving `out` alone so the
/// caller's transparent fill stands.
bool sampleBilinear(const QImage &source, double cornerX, double cornerY, quint8 out[4])
{
    const int width = source.width(), height = source.height();
    const double x = cornerX - 0.5, y = cornerY - 0.5;
    if (x < -0.5 || y < -0.5 || x > width - 0.5 || y > height - 0.5)
        return false;
    const double clampedX = std::clamp(x, 0.0, double(width - 1));
    const double clampedY = std::clamp(y, 0.0, double(height - 1));
    const int x0 = int(clampedX), y0 = int(clampedY);
    const int x1 = std::min(x0 + 1, width - 1), y1 = std::min(y0 + 1, height - 1);
    const double fx = clampedX - x0, fy = clampedY - y0;
    const quint8 *row0 = source.constScanLine(y0);
    const quint8 *row1 = source.constScanLine(y1);
    for (int channel = 0; channel < 4; ++channel) {
        const double a = row0[x0 * 4 + channel], b = row0[x1 * 4 + channel];
        const double c = row1[x0 * 4 + channel], d = row1[x1 * 4 + channel];
        const double top = a + (b - a) * fx, bottom = c + (d - c) * fx;
        out[channel] = quint8(std::clamp(std::lround(top + (bottom - top) * fy), 0L, 255L));
    }
    return true;
}

/// The Catmull-Rom cubic kernel, the one the original's warp offers beside bilinear. It is a cubic
/// B-spline family member with a negative lobe, so it can overshoot a hard edge; the weights still
/// sum to one, and on the grid they are exactly one at the sample and zero at the other three taps.
///
///   k(s) = 1.5|s|^3 - 2.5|s|^2 + 1                  for |s| <= 1
///   k(s) = -0.5|s|^3 + 2.5|s|^2 - 4|s| + 2          for 1 < |s| < 2
///   k(s) = 0                                        otherwise
double cubicWeight(double distance)
{
    const double s = std::abs(distance);
    if (s <= 1.0)
        return (1.5 * s - 2.5) * s * s + 1.0;
    if (s < 2.0)
        return (-0.5 * s + 2.5) * s * s - 4.0 * s + 2.0;
    return 0.0;
}

/// Bicubic sample of an RGBA8888 picture at a point in corner coordinates, where pixel i covers i
/// to i + 1. The four by four footprint is clamped at the border, so an edge pixel stands in for the
/// one past it, and the overshoot the kernel produces is clamped into 0…255. The footprint rule is
/// the bilinear sample's: a point outside the picture returns false and leaves `out` alone.
///
/// A sample that lands on a pixel center takes that pixel whole. The kernel's weights are one and
/// zero on the grid, but only to within rounding once the homography has produced the coordinate;
/// pinning the grid hit is what lets an untransformed picture come back bit for bit.
bool sampleBicubic(const QImage &source, double cornerX, double cornerY, quint8 out[4])
{
    const int width = source.width(), height = source.height();
    const double x = cornerX - 0.5, y = cornerY - 0.5;
    if (x < -0.5 || y < -0.5 || x > width - 0.5 || y > height - 0.5)
        return false;
    const double clampedX = std::clamp(x, 0.0, double(width - 1));
    const double clampedY = std::clamp(y, 0.0, double(height - 1));
    // A grid hit is a pixel center up to floating point noise, far below a millionth of a pixel.
    constexpr double kGrid = 1e-6;
    const double nearestX = std::round(clampedX), nearestY = std::round(clampedY);
    if (std::abs(clampedX - nearestX) < kGrid && std::abs(clampedY - nearestY) < kGrid) {
        const quint8 *pixel = source.constScanLine(int(nearestY)) + int(nearestX) * 4;
        for (int channel = 0; channel < 4; ++channel)
            out[channel] = pixel[channel];
        return true;
    }

    const int x0 = int(clampedX), y0 = int(clampedY);
    const double fx = clampedX - x0, fy = clampedY - y0;
    double sum[4] = {};
    for (int tapY = -1; tapY <= 2; ++tapY) {
        const double wy = cubicWeight(fy - tapY);
        if (wy == 0.0)
            continue;
        const int sy = std::clamp(y0 + tapY, 0, height - 1);
        const quint8 *row = source.constScanLine(sy);
        for (int tapX = -1; tapX <= 2; ++tapX) {
            const double weight = wy * cubicWeight(fx - tapX);
            if (weight == 0.0)
                continue;
            const int sx = std::clamp(x0 + tapX, 0, width - 1);
            const quint8 *pixel = row + sx * 4;
            for (int channel = 0; channel < 4; ++channel)
                sum[channel] += weight * pixel[channel];
        }
    }
    for (int channel = 0; channel < 4; ++channel)
        out[channel] = quint8(std::clamp(std::lround(sum[channel]), 0L, 255L));
    return true;
}

/// The inverse of a projective matrix, so the warp can be solved one way and read the other. Returns
/// false when the matrix is singular, which a collapsed corner set makes it.
bool invertHomography(const double matrix[9], double inverse[9])
{
    const double a = matrix[0], b = matrix[1], c = matrix[2];
    const double d = matrix[3], e = matrix[4], f = matrix[5];
    const double g = matrix[6], h = matrix[7], i = matrix[8];
    const double determinant = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (std::abs(determinant) < 1e-12)
        return false;
    inverse[0] = (e * i - f * h) / determinant;
    inverse[1] = (c * h - b * i) / determinant;
    inverse[2] = (b * f - c * e) / determinant;
    inverse[3] = (f * g - d * i) / determinant;
    inverse[4] = (a * i - c * g) / determinant;
    inverse[5] = (c * d - a * f) / determinant;
    inverse[6] = (d * h - e * g) / determinant;
    inverse[7] = (b * g - a * h) / determinant;
    inverse[8] = (a * e - b * d) / determinant;
    return true;
}

/// Whether four destination corners describe a warp worth solving: the quad has to enclose some
/// area, and no three corners may fall in line, which is what a collapsed handle drag looks like.
bool quadUsable(const std::array<Point, 4> &quad)
{
    // Twice the signed area of the corner polygon, so half a square pixel is the threshold.
    double twiceArea = 0;
    for (int index = 0; index < 4; ++index) {
        const Point &a = quad[index], &b = quad[(index + 1) % 4];
        twiceArea += a.x * b.y - b.x * a.y;
    }
    if (std::abs(twiceArea) < 1.0)
        return false;
    for (int index = 0; index < 4; ++index) {
        const Point &a = quad[index], &b = quad[(index + 1) % 4], &c = quad[(index + 2) % 4];
        const double abX = b.x - a.x, abY = b.y - a.y;
        const double bcX = c.x - b.x, bcY = c.y - b.y;
        const double cross = abX * bcY - abY * bcX;
        const double scale = std::hypot(abX, abY) * std::hypot(bcX, bcY);
        if (scale > 0.0 && std::abs(cross) <= scale * 1e-9)
            return false;
    }
    return true;
}

/// The most pixels a warp may produce, the same ceiling the PSD reader puts on a canvas.
constexpr qint64 kMaxFreeTransformPixels = 100'000'000;

/// The four corners of the warped picture, in this build's coordinates (y down from the top).
std::array<Point, 4> warpedCorners(const RawGeometrySettings &settings, int width, int height)
{
    const double w = width, h = height;
    const double strength = settings.projection == RawProjection::Perspective ? 1.0 : 0.55;
    // The sliders plus whatever Upright's guides ask for, which is how the original combines them.
    const GeometryCorrections corrections = effectiveCorrections(settings);
    const double vertical = clampSetting(corrections.vertical, -100, 100) / 100.0 * w * 0.18 * strength;
    const double horizontal = clampSetting(corrections.horizontal, -100, 100) / 100.0 * h * 0.18 * strength;
    const double aspectScale = 1.0 + clampSetting(settings.aspect, -100, 100) / 200.0;
    const double zoom = 1.0 + clampSetting(settings.scale, -100, 100) / 100.0;
    const double shiftX = clampSetting(settings.offsetX, -100, 100) / 100.0 * w * 0.15;
    const double shiftY = clampSetting(settings.offsetY, -100, 100) / 100.0 * h * 0.15;
    const double radians = clampSetting(corrections.rotate, -45, 45) * 3.14159265358979323846 / 180.0;

    // The original works with y up from the bottom; this build's corners are named in its own frame,
    // so the vertical offsets that widen the top in the original widen the top here too.
    std::array<Point, 4> corners = { {
        { -vertical + shiftX, shiftY },                        // top left
        { w + vertical + shiftX, shiftY },                     // top right
        { w + horizontal + shiftX, h - shiftY },               // bottom right
        { -horizontal + shiftX, h - shiftY },                  // bottom left
    } };
    const Point center{ w / 2 + shiftX, h / 2 + shiftY };
    const auto rotateAboutCenter = [&](Point point) {
        const double dx = point.x - center.x, dy = point.y - center.y;
        const double cosine = std::cos(radians), sine = std::sin(radians);
        return Point{ center.x + dx * cosine - dy * sine, center.y + dx * sine + dy * cosine };
    };
    const auto scaleAboutCenter = [&](Point point) {
        return Point{ center.x + (point.x - center.x) * aspectScale, center.y + (point.y - center.y) / aspectScale };
    };
    const auto zoomAboutCenter = [&](Point point) {
        return Point{ center.x + (point.x - center.x) * zoom, center.y + (point.y - center.y) * zoom };
    };
    for (Point &corner : corners) {
        corner = rotateAboutCenter(corner);
        if (aspectScale != 1)
            corner = scaleAboutCenter(corner);
        if (zoom != 1)
            corner = zoomAboutCenter(corner);
    }
    return corners;
}

/// The biggest axis-aligned rectangle inside the warped quad, in the quad's own frame.
bool inscribedRect(const std::array<Point, 4> &quad, double &left, double &top, double &right, double &bottom)
{
    left = std::max(quad[0].x, quad[3].x);
    right = std::min(quad[1].x, quad[2].x);
    top = std::max(quad[0].y, quad[1].y);
    bottom = std::min(quad[2].y, quad[3].y);
    return right > left + 0.5 && bottom > top + 0.5;
}

} // namespace

double RawGeometryGuide::length() const
{
    return std::hypot(endX - startX, endY - startY);
}

GeometryCorrections guidedCorrections(const std::vector<RawGeometryGuide> &guides)
{
    // The original reads the first line that is long enough to be a line, straightens by its angle,
    // and tips the perspective by the second one: a steep second line is a vertical correction, a
    // shallow one a horizontal.
    constexpr double kShortest = 1e-4;
    const RawGeometryGuide *first = nullptr;
    for (const RawGeometryGuide &guide : guides) {
        if (guide.length() > kShortest) {
            first = &guide;
            break;
        }
    }
    if (!first)
        return {};
    const double dx = first->endX - first->startX, dy = first->endY - first->startY;
    const double angle = std::atan2(dy, dx) * 180.0 / 3.14159265358979323846;
    GeometryCorrections corrections;
    corrections.rotate = -angle;
    if (corrections.rotate > 45)
        corrections.rotate -= 90;
    else if (corrections.rotate < -45)
        corrections.rotate += 90;

    if (guides.size() > 1) {
        const RawGeometryGuide &second = guides[1];
        if (second.length() > kShortest) {
            const double secondAngle =
                std::atan2(second.endY - second.startY, second.endX - second.startX) * 180.0 / 3.14159265358979323846;
            if (std::abs(secondAngle) > 45)
                corrections.vertical = secondAngle > 0 ? 25 : -25;
            else
                corrections.horizontal = secondAngle > 0 ? 25 : -25;
        }
    }
    return corrections;
}

GeometryCorrections effectiveCorrections(const RawGeometrySettings &settings)
{
    GeometryCorrections corrections;
    corrections.vertical = settings.vertical;
    corrections.horizontal = settings.horizontal;
    corrections.rotate = settings.rotate;
    if (settings.upright == RawUpright::Guided) {
        const GeometryCorrections guided = guidedCorrections(settings.guides);
        corrections.vertical += guided.vertical;
        corrections.horizontal += guided.horizontal;
        corrections.rotate += guided.rotate;
    }
    return corrections;
}


bool rawGeometryActive(const RawGeometrySettings &settings)
{
    if (settings.vertical != 0 || settings.horizontal != 0 || settings.rotate != 0 || settings.aspect != 0
        || settings.scale != 0 || settings.offsetX != 0 || settings.offsetY != 0)
        return true;
    // A Guided choice only counts once a line is long enough to read: an empty choice must not warp
    // the picture, which is the original's rule too.
    if (settings.upright != RawUpright::Guided)
        return false;
    const GeometryCorrections guided = guidedCorrections(settings.guides);
    return guided.vertical != 0 || guided.horizontal != 0 || guided.rotate != 0;
}

QImage applyRawGeometry(const QImage &image, const RawGeometrySettings &settings)
{
    if (image.isNull() || !rawGeometryActive(settings))
        return image;
    const QImage source = image.format() == QImage::Format_RGBA8888
        ? image
        : image.convertToFormat(QImage::Format_RGBA8888);
    const int width = source.width(), height = source.height();

    const std::array<Point, 4> corners = warpedCorners(settings, width, height);
    // The homography sends the warped picture's corners back to the source rectangle, so each
    // destination pixel finds where it came from.
    const std::array<Point, 4> sourceCorners = { {
        { 0, 0 }, { double(width), 0 }, { double(width), double(height) }, { 0, double(height) },
    } };
    double matrix[9] = {};
    if (!solveHomography(corners, sourceCorners, matrix))
        return source;

    QImage warped(width, height, QImage::Format_RGBA8888);
    warped.fill(Qt::transparent);
    for (int y = 0; y < height; ++y) {
        quint8 *row = warped.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const double dx = x + 0.5, dy = y + 0.5;
            const double denominator = matrix[6] * dx + matrix[7] * dy + matrix[8];
            if (std::abs(denominator) < 1e-12)
                continue;
            const double sx = (matrix[0] * dx + matrix[1] * dy + matrix[2]) / denominator;
            const double sy = (matrix[3] * dx + matrix[4] * dy + matrix[5]) / denominator;
            // The homography works in corner coordinates, where pixel i covers i to i + 1, so a
            // sample lands on an index only after the half pixel comes off; the helper does that.
            sampleBilinear(source, sx, sy, row + x * 4);
        }
    }

    if (!settings.constrainCrop)
        return warped;
    double left = 0, top = 0, right = 0, bottom = 0;
    if (!inscribedRect(corners, left, top, right, bottom))
        return warped;
    const QRect crop(int(std::ceil(left)), int(std::ceil(top)), int(std::floor(right - left)),
                     int(std::floor(bottom - top)));
    if (crop.isEmpty() || (crop.width() >= width && crop.height() >= height))
        return warped;
    // Trimmed to what the warp kept, then scaled back to the picture's own size.
    return warped.copy(crop).scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

QImage applyFreeTransform(const QImage &image, const FreeTransformCorners &corners, WarpSampling sampling)
{
    if (image.isNull())
        return QImage();
    const QImage source = image.format() == QImage::Format_RGBA8888
        ? image
        : image.convertToFormat(QImage::Format_RGBA8888);
    const int width = source.width(), height = source.height();
    if (width <= 0 || height <= 0)
        return QImage();
    // The area is measured before anything is allocated, in qint64 so a large picture cannot wrap
    // its way under the limit.
    if (qint64(width) * qint64(height) > kMaxFreeTransformPixels)
        return QImage();

    const std::array<Point, 4> quad = { {
        { corners.topLeft.x(), corners.topLeft.y() },
        { corners.topRight.x(), corners.topRight.y() },
        { corners.bottomRight.x(), corners.bottomRight.y() },
        { corners.bottomLeft.x(), corners.bottomLeft.y() },
    } };
    if (!quadUsable(quad))
        return QImage();

    // The map in the form the task is stated in: the unit square onto the destination quad.
    const std::array<Point, 4> unitSquare = { {
        { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 },
    } };
    double toQuad[9] = {};
    if (!solveHomography(unitSquare, quad, toQuad))
        return QImage();
    // Sampling runs the other way, so the matrix is inverted rather than solved a second time.
    double toUnitSquare[9] = {};
    if (!invertHomography(toQuad, toUnitSquare))
        return QImage();

    QImage warped(width, height, QImage::Format_RGBA8888);
    warped.fill(Qt::transparent);
    for (int y = 0; y < height; ++y) {
        quint8 *row = warped.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const double dx = x + 0.5, dy = y + 0.5;
            const double denominator = toUnitSquare[6] * dx + toUnitSquare[7] * dy + toUnitSquare[8];
            if (std::abs(denominator) < 1e-12)
                continue;
            // Where this destination pixel sits in the unit square, and so in the source's corner
            // coordinates, where pixel i covers i to i + 1; the helper takes off the half pixel.
            const double unitX =
                (toUnitSquare[0] * dx + toUnitSquare[1] * dy + toUnitSquare[2]) / denominator;
            const double unitY =
                (toUnitSquare[3] * dx + toUnitSquare[4] * dy + toUnitSquare[5]) / denominator;
            const double sourceX = unitX * width, sourceY = unitY * height;
            if (sampling == WarpSampling::Bicubic)
                sampleBicubic(source, sourceX, sourceY, row + x * 4);
            else
                sampleBilinear(source, sourceX, sourceY, row + x * 4);
        }
    }
    return warped;
}

bool makeGpuWarp(const FreeTransformCorners &corners, const QSize &sourceSize, bool bicubic,
                 GpuWarp *out)
{
    if (!out || sourceSize.isEmpty() || sourceSize.width() <= 0 || sourceSize.height() <= 0)
        return false;
    *out = GpuWarp();

    // The same homography `applyFreeTransform` solves, and the same inversion, so the GPU samples
    // with the matrix the CPU would rather than one of its own.
    const std::array<Point, 4> quad = { {
        { corners.topLeft.x(), corners.topLeft.y() },
        { corners.topRight.x(), corners.topRight.y() },
        { corners.bottomRight.x(), corners.bottomRight.y() },
        { corners.bottomLeft.x(), corners.bottomLeft.y() },
    } };
    if (!quadUsable(quad))
        return false;
    const std::array<Point, 4> unitSquare = { {
        { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 },
    } };
    double toQuad[9] = {};
    if (!solveHomography(unitSquare, quad, toQuad))
        return false;
    double toUnitSquare[9] = {};
    if (!invertHomography(toQuad, toUnitSquare))
        return false;

    for (int i = 0; i < 9; ++i)
        out->inverse[i] = toUnitSquare[i];
    out->sourceSize = sourceSize;
    out->bicubic = bicubic;
    out->enabled = true;
    return true;
}
QRectF marqueeRect(const QPointF &anchor, const QPointF &current, bool fromCenter)
{
    if (!fromCenter)
        return QRectF(anchor, current).normalized();
    const QPointF reach = current - anchor;
    return QRectF(anchor - reach, anchor + reach).normalized();
}
QImage rotatedCrop(const QImage &image, const QRectF &rect, double angleDegrees)
{
    if (image.isNull())
        return QImage();
    const int width = int(rect.width()), height = int(rect.height());
    if (width <= 0 || height <= 0)
        return QImage();
    // At no angle nothing is resampled, so the answer is the picture's own pixels in its own
    // format: the copy, down to the byte and the pixel format.
    if (angleDegrees == 0.0)
        return image.copy(int(rect.x()), int(rect.y()), width, height);
    if (qint64(width) * qint64(height) > kMaxFreeTransformPixels)
        return QImage();

    const QImage source = image.format() == QImage::Format_RGBA8888
        ? image
        : image.convertToFormat(QImage::Format_RGBA8888);
    // The turn is about the picture's own centre, so the crop is read in the frame the turn leaves
    // the picture in: the rect's position there is where its pixels are looked for.
    const double centreX = source.width() / 2.0, centreY = source.height() / 2.0;
    const double radians = angleDegrees * 3.14159265358979323846 / 180.0;
    const double cosine = std::cos(radians), sine = std::sin(radians);

    QImage cropped(width, height, QImage::Format_RGBA8888);
    cropped.fill(Qt::transparent);
    for (int y = 0; y < height; ++y) {
        quint8 *row = cropped.scanLine(y);
        for (int x = 0; x < width; ++x) {
            // Each destination pixel's centre, measured from the picture's centre in the turned
            // frame, then turned back the other way to find the source point it came from. A
            // positive angle is clockwise on screen, which is a positive turn in this build's
            // y-down coordinates, so the inverse is the turn by minus the angle.
            const double dx = rect.x() + x + 0.5 - centreX;
            const double dy = rect.y() + y + 0.5 - centreY;
            const double sourceX = centreX + dx * cosine + dy * sine;
            const double sourceY = centreY - dx * sine + dy * cosine;
            // The sample takes corner coordinates, where pixel i covers i to i + 1; the half pixel
            // is already in the point, and the helper takes it off once. Bilinear is the filter the
            // free transform samples with by default, and at no angle it lands on pixel centres and
            // returns them whole, which is what keeps a straight crop exact.
            sampleBilinear(source, sourceX, sourceY, row + x * 4);
        }
    }
    return cropped;
}

} // namespace comp