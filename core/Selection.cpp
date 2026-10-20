#include "Selection.h"

#include "Wand.h"

#include "Surface.h"

#include <QPainter>
#include <QVector>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace comp {
namespace {

QImage emptyCoverage(QSize size)
{
    QImage coverage(size, QImage::Format_Grayscale8);
    coverage.fill(0);
    return coverage;
}

/// Rasterizes a shape into coverage: antialiased edges give a shape selection the soft border
/// Photoshop draws, rather than a staircase.
QImage rasterize(QSize document, const std::function<void(QPainter &)> &draw)
{
    QImage coverage = emptyCoverage(document);
    QPainter painter(&coverage);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    draw(painter);
    painter.end();
    return coverage;
}

QImage combine(const QImage &first, const QImage &second, int operation)
{
    // 0 union, 1 subtract, 2 intersect
    QImage result(first.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < first.height(); ++y) {
        const uchar *a = first.constScanLine(y);
        const uchar *b = second.constScanLine(y);
        uchar *out = result.scanLine(y);
        for (int x = 0; x < first.width(); ++x) {
            const int value = operation == 0 ? std::max(a[x], b[x])
                : operation == 1           ? std::max(0, int(a[x]) - int(b[x]))
                                           : std::min(a[x], b[x]);
            out[x] = uchar(value);
        }
    }
    return result;
}

/// The average color of the one-pixel frame around the image. The subject estimate treats this
/// as the background it is looking for a subject against.
QRgb borderAverageColor(const QImage &pixels)
{
    const int width = pixels.width(), height = pixels.height();
    double red = 0, green = 0, blue = 0;
    qint64 samples = 0;
    const auto sample = [&](int x, int y) {
        const QRgb pixel = reinterpret_cast<const QRgb *>(pixels.constScanLine(y))[x];
        red += qRed(pixel);
        green += qGreen(pixel);
        blue += qBlue(pixel);
        ++samples;
    };
    for (int x = 0; x < width; ++x) {
        sample(x, 0);
        sample(x, height - 1);
    }
    for (int y = 1; y + 1 < height; ++y) {
        sample(0, y);
        sample(width - 1, y);
    }
    if (samples == 0)
        return qRgb(0, 0, 0);
    return qRgb(int(red / samples + 0.5), int(green / samples + 0.5), int(blue / samples + 0.5));
}

/// A small box blur over 8-bit gray, used to soften a hard mask edge. Separable, with the edge
/// pixels repeated, so a mask that is all 255 stays all 255.
QImage boxBlurGray(const QImage &coverage, int radius)
{
    const QImage gray = coverage.format() == QImage::Format_Grayscale8
        ? coverage
        : coverage.convertToFormat(QImage::Format_Grayscale8);
    const int width = gray.width(), height = gray.height();
    const int reach = std::max(1, radius);
    const int span = 2 * reach + 1;
    QImage result(gray.size(), QImage::Format_Grayscale8);
    std::vector<int> horizontal(size_t(width) * size_t(height));
    for (int y = 0; y < height; ++y) {
        const uchar *line = gray.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            int sum = 0;
            for (int dx = -reach; dx <= reach; ++dx)
                sum += line[std::clamp(x + dx, 0, width - 1)];
            horizontal[size_t(y) * size_t(width) + size_t(x)] = sum;
        }
    }
    for (int y = 0; y < height; ++y) {
        uchar *out = result.scanLine(y);
        for (int x = 0; x < width; ++x) {
            int sum = 0;
            for (int dy = -reach; dy <= reach; ++dy)
                sum += horizontal[size_t(std::clamp(y + dy, 0, height - 1)) * size_t(width) + size_t(x)];
            out[x] = uchar((sum + span * span / 2) / (span * span));
        }
    }
    return result;
}

} // namespace

Selection Selection::everything(QSize document)
{
    Selection selection;
    selection.m_documentSize = document;
    return selection;
}

Selection Selection::rectangle(QSize document, const QRectF &rect)
{
    Selection selection;
    selection.m_documentSize = document;
    selection.m_coverage = rasterize(document, [&](QPainter &painter) { painter.drawRect(rect); });
    return selection;
}

Selection Selection::ellipse(QSize document, const QRectF &rect)
{
    Selection selection;
    selection.m_documentSize = document;
    selection.m_coverage = rasterize(document, [&](QPainter &painter) { painter.drawEllipse(rect); });
    return selection;
}

Selection Selection::polygon(QSize document, const QPolygonF &points)
{
    Selection selection;
    selection.m_documentSize = document;
    if (points.size() < 3)
        return selection;
    selection.m_coverage = rasterize(document, [&](QPainter &painter) { painter.drawPolygon(points); });
    return selection;
}

QRect Selection::bounds() const
{
    if (m_coverage.isNull())
        return QRect(QPoint(0, 0), m_documentSize);
    int left = m_coverage.width(), top = m_coverage.height(), right = -1, bottom = -1;
    for (int y = 0; y < m_coverage.height(); ++y) {
        const uchar *line = m_coverage.constScanLine(y);
        for (int x = 0; x < m_coverage.width(); ++x) {
            if (line[x] == 0)
                continue;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
    }
    if (right < 0)
        return {};
    return QRect(QPoint(left, top), QPoint(right, bottom));
}

double Selection::coverageAt(int x, int y) const
{
    if (m_coverage.isNull())
        return 1.0;
    if (x < 0 || y < 0 || x >= m_coverage.width() || y >= m_coverage.height())
        return 0.0;
    return m_coverage.constScanLine(y)[x] / 255.0;
}

Selection Selection::united(const Selection &other) const
{
    if (!isActive())
        return *this; // everything, plus anything, is everything
    if (!other.isActive())
        return other;
    Selection result;
    result.m_documentSize = m_documentSize;
    result.m_coverage = combine(m_coverage, other.m_coverage, 0);
    return result;
}

Selection Selection::subtracted(const Selection &other) const
{
    if (!isActive() || !other.isActive())
        return *this;
    Selection result;
    result.m_documentSize = m_documentSize;
    result.m_coverage = combine(m_coverage, other.m_coverage, 1);
    return result;
}

Selection Selection::intersected(const Selection &other) const
{
    if (!isActive())
        return other;
    if (!other.isActive())
        return *this;
    Selection result;
    result.m_documentSize = m_documentSize;
    result.m_coverage = combine(m_coverage, other.m_coverage, 2);
    return result;
}

Selection Selection::feathered(double radius) const
{
    if (!isActive() || radius <= 0)
        return *this;
    Selection result;
    result.m_documentSize = m_documentSize;
    result.m_coverage = blurGray(m_coverage, radius / 2.0);
    return result;
}

Selection Selection::expanded(int pixels) const
{
    if (!isActive() || pixels <= 0)
        return *this;
    Selection result;
    result.m_documentSize = m_documentSize;
    result.m_coverage = growGray(m_coverage, pixels);
    return result;
}

Selection Selection::contracted(int pixels) const
{
    if (!isActive() || pixels <= 0)
        return *this;
    Selection result;
    result.m_documentSize = m_documentSize;
    result.m_coverage = shrinkGray(m_coverage, pixels);
    return result;
}

Selection Selection::flood(const QImage &documentPixels, QPoint seed, int tolerance, bool contiguous)
{
    return floodWithRadius(documentPixels, seed, tolerance, 0, contiguous);
}

Selection Selection::floodWithRadius(const QImage &documentPixels, QPoint seed, int tolerance, int radius,
                                     bool contiguous)
{
    // The original app's own wand kernel: premultiplied comparison and, with a radius, a
    // reference color averaged around the seed.
    return wandSelection(documentPixels, seed, tolerance, radius, contiguous);
}

Selection Selection::fromCoverage(const QImage &coverage)
{
    Selection selection;
    if (coverage.isNull())
        return selection;
    selection.m_coverage = coverage.format() == QImage::Format_Grayscale8
        ? coverage
        : coverage.convertToFormat(QImage::Format_Grayscale8);
    selection.m_documentSize = selection.m_coverage.size();
    return selection;
}
Selection Selection::byColor(const QImage &documentPixels, QPoint seed, int tolerance)
{
    return flood(documentPixels, seed, tolerance, false);
}

Selection Selection::colorRange(const QImage &documentPixels, const QColor &wanted, double fuzziness,
                                const QVector<QColor> &excluded)
{
    // The Color Range kernel compares straight channels against the sampled colors, so this converts
    // the same way and measures the same distance: the largest of the three channel differences. Only
    // the exclusion rule is new, and it keeps a pixel for `wanted` while an excluded color is farther
    // from it, so excluding a neighboring color carves out that color's area rather than everything
    // within its fuzziness (which would take the wanted color with it).
    if (documentPixels.isNull())
        return Selection::none();
    const QImage input = documentPixels.format() == QImage::Format_RGBA8888_Premultiplied
        ? documentPixels
        : documentPixels.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const int width = input.width(), height = input.height();
    if (width <= 0 || height <= 0)
        return Selection::none();

    const auto channelDistance = [](const int rgb[3], const QColor &color) {
        return std::max({std::abs(rgb[0] - color.red()), std::abs(rgb[1] - color.green()),
                         std::abs(rgb[2] - color.blue())});
    };
    const double limit = fuzziness > 0 ? fuzziness : 0.0;

    QImage coverage(width, height, QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        const uchar *row = input.constScanLine(y);
        uchar *out = coverage.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const uchar *pixel = row + x * 4;
            const int alpha = pixel[3];
            if (alpha == 0) {
                out[x] = 0; // transparent pixels never match, exactly as the kernel decides
                continue;
            }
            int rgb[3];
            for (int channel = 0; channel < 3; ++channel)
                rgb[channel] = (pixel[channel] * 255 + alpha / 2) / alpha; // straight color
            const int distance = channelDistance(rgb, wanted);
            bool selected = double(distance) <= limit;
            // The kernel rule, copied exactly: a pixel in range of the wanted color and in range of
            // no excluded one. It does not ask which color is nearer, so an excluded color whose
            // range overlaps the wanted one takes that overlap with it, exactly as the original does.
            for (const QColor &color : excluded) {
                if (channelDistance(rgb, color) <= limit) {
                    selected = false;
                    break;
                }
            }
            out[x] = selected ? 255 : 0;
        }
    }
    return Selection::fromCoverage(coverage);
}

Selection Selection::subjectEstimate(const QImage &documentPixels, double tolerance)
{
    // A stand-in for Select Subject, made from plain image processing rather than a segmentation
    // model. The border frame is taken as the background color; every pixel farther than
    // `tolerance` from it, as a normalized Euclidean RGB distance, is foreground; only the largest
    // 8-connected foreground component is kept, so speckles and detached bits drop out; and the
    // result is softened with a 3x3 box blur. It knows nothing about subjects, faces or objects:
    // whatever stands out from the border is the subject.
    if (documentPixels.isNull())
        return Selection();

    const QImage pixels = documentPixels.convertToFormat(QImage::Format_RGB32);
    const int width = pixels.width(), height = pixels.height();
    if (width <= 0 || height <= 0)
        return Selection();

    const QRgb background = borderAverageColor(pixels);
    const double backgroundRed = qRed(background) / 255.0;
    const double backgroundGreen = qGreen(background) / 255.0;
    const double backgroundBlue = qBlue(background) / 255.0;
    // The largest distance two colors can have is sqrt(3); scaling by it puts tolerance in 0…1.
    const double maximumDistance = std::sqrt(3.0);
    const double cutoff = std::clamp(tolerance, 0.0, 1.0);

    std::vector<uchar> foreground(size_t(width) * size_t(height), 0);
    for (int y = 0; y < height; ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(pixels.constScanLine(y));
        for (int x = 0; x < width; ++x) {
            const double red = qRed(line[x]) / 255.0 - backgroundRed;
            const double green = qGreen(line[x]) / 255.0 - backgroundGreen;
            const double blue = qBlue(line[x]) / 255.0 - backgroundBlue;
            const double distance = std::sqrt(red * red + green * green + blue * blue) / maximumDistance;
            if (distance > cutoff)
                foreground[size_t(y) * size_t(width) + size_t(x)] = 1;
        }
    }

    // 8-connected components, flood-filled with an explicit stack; the largest one wins, and ties
    // go to the one found first in scan order.
    const int pixelCount = width * height;
    std::vector<int> label(size_t(width) * size_t(height), -1);
    int nextLabel = 0;
    int largestLabel = -1;
    int largestCount = 0;
    std::vector<int> pending;
    for (int start = 0; start < pixelCount; ++start) {
        if (!foreground[size_t(start)] || label[size_t(start)] != -1)
            continue;
        const int current = nextLabel++;
        int count = 0;
        pending.assign(1, start);
        label[size_t(start)] = current;
        while (!pending.empty()) {
            const int index = pending.back();
            pending.pop_back();
            ++count;
            const int x = index % width, y = index / width;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0)
                        continue;
                    const int neighbourX = x + dx, neighbourY = y + dy;
                    if (neighbourX < 0 || neighbourY < 0 || neighbourX >= width || neighbourY >= height)
                        continue;
                    const size_t neighbour = size_t(neighbourY) * size_t(width) + size_t(neighbourX);
                    if (!foreground[neighbour] || label[neighbour] != -1)
                        continue;
                    label[neighbour] = current;
                    pending.push_back(int(neighbour));
                }
            }
        }
        if (count > largestCount) {
            largestCount = count;
            largestLabel = current;
        }
    }

    QImage mask(width, height, QImage::Format_Grayscale8);
    mask.fill(0);
    for (int y = 0; y < height; ++y) {
        uchar *out = mask.scanLine(y);
        for (int x = 0; x < width; ++x) {
            if (largestLabel >= 0 && label[size_t(y) * size_t(width) + size_t(x)] == largestLabel)
                out[x] = 255;
        }
    }

    // One pixel of blur, so the mask edge is not a staircase; the interior stays fully selected.
    return Selection::fromCoverage(boxBlurGray(mask, 1));
}

SelectionMode selectionModeFor(bool shift, bool alt)
{
    // Photoshop's mapping: Alt subtracts, Shift adds, both together keep the overlap.
    if (shift && alt)
        return SelectionMode::Intersect;
    if (alt)
        return SelectionMode::Subtract;
    if (shift)
        return SelectionMode::Add;
    return SelectionMode::Replace;
}

Selection combinedSelection(const Selection &current, const Selection &next, SelectionMode mode)
{
    if (mode == SelectionMode::Replace || !current.isActive())
        return next;
    switch (mode) {
    case SelectionMode::Add:
        return current.united(next);
    case SelectionMode::Subtract:
        return current.subtracted(next);
    case SelectionMode::Intersect:
        return current.intersected(next);
    case SelectionMode::Replace:
        break;
    }
    return next;
}
} // namespace comp
