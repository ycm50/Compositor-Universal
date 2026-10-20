#include "Edits.h"

#include "Selection.h"

#include <QPainter>
#include <QTransform>

#include <algorithm>
#include <cmath>

namespace comp {
namespace {

bool validSize(QSize size, QString *reason)
{
    if (size.width() < 1 || size.height() < 1 || size.width() > Manifest::kMaxSide
        || size.height() > Manifest::kMaxSide) {
        if (reason)
            *reason = QStringLiteral("The canvas must be between 1 and 30,000 pixels a side.");
        return false;
    }
    return true;
}

/// A resampled copy, smooth unless the layer asked for nearest.
QImage resampled(const QImage &image, QSize size, Sampling sampling)
{
    if (image.size() == size)
        return image;
    return image.scaled(size, Qt::IgnoreAspectRatio,
                        sampling == Sampling::Nearest ? Qt::FastTransformation : Qt::SmoothTransformation);
}

} // namespace

bool resizeCanvas(Project &project, QSize newSize, QPoint offset, QString *reason)
{
    if (!validSize(newSize, reason))
        return false;
    Manifest &manifest = project.manifest;
    manifest.width = newSize.width();
    manifest.height = newSize.height();
    for (LayerRecord &layer : manifest.layers) {
        layer.transform.origin += QPointF(offset);
        // A mask placed apart from its layer moves with the document too.
        if (layer.maskPlacement)
            layer.maskPlacement->origin += QPointF(offset);
    }
    for (Guide &guide : manifest.guides) {
        if (guide.axis == QLatin1StringView("horizontal"))
            guide.position += offset.y();
        else
            guide.position += offset.x();
    }
    return true;
}

bool resizeImage(Project &project, QSize newSize, QString *reason)
{
    if (!validSize(newSize, reason))
        return false;
    Manifest &manifest = project.manifest;
    const double sx = double(newSize.width()) / std::max(1, manifest.width);
    const double sy = double(newSize.height()) / std::max(1, manifest.height);

    for (LayerRecord &layer : manifest.layers) {
        layer.transform.origin = QPointF(layer.transform.origin.x() * sx, layer.transform.origin.y() * sy);
        layer.transform.size = QSizeF(layer.transform.size.width() * sx,
                                      layer.transform.size.height() * sy);
        if (layer.maskPlacement) {
            layer.maskPlacement->origin = QPointF(layer.maskPlacement->origin.x() * sx, layer.maskPlacement->origin.y() * sy);
            layer.maskPlacement->size = QSizeF(layer.maskPlacement->size.width() * sx,
                                               layer.maskPlacement->size.height() * sy);
        }
        if (const auto found = project.images.find(layer.id); found != project.images.end()) {
            QImage &pixels = *found;
            const QSize target(std::max(1, int(std::lround(pixels.width() * sx))),
                               std::max(1, int(std::lround(pixels.height() * sy))));
            pixels = resampled(pixels, target, layer.transform.sampling);
            // The 16-bit pixels are the same picture at more depth, so they are resampled too:
            // leaving them alone would leave a sharp copy that no longer lines up.
            if (const auto deep = project.deep.find(layer.id); deep != project.deep.end() && !deep->isNull())
                *deep = resampled(*deep, target, layer.transform.sampling);
        }
        if (const auto found = project.masks.find(layer.id); found != project.masks.end()) {
            QImage &mask = *found;
            const QSize target(std::max(1, int(std::lround(mask.width() * sx))),
                               std::max(1, int(std::lround(mask.height() * sy))));
            mask = mask.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                       .convertToFormat(QImage::Format_Grayscale8);
        }
    }
    for (Guide &guide : manifest.guides)
        guide.position *= guide.axis == QLatin1StringView("horizontal") ? sy : sx;

    manifest.width = newSize.width();
    manifest.height = newSize.height();
    manifest.resolution *= sx;
    if (manifest.resolution < 1)
        manifest.resolution = 72;
    return true;
}

bool cropCanvas(Project &project, QRect rect, QString *reason)
{
    if (!validSize(rect.size(), reason))
        return false;
    Manifest &manifest = project.manifest;
    const QPoint offset = rect.topLeft();
    manifest.width = rect.width();
    manifest.height = rect.height();
    for (LayerRecord &layer : manifest.layers) {
        layer.transform.origin -= QPointF(offset);
        if (layer.maskPlacement)
            layer.maskPlacement->origin -= QPointF(offset);
    }
    for (Guide &guide : manifest.guides)
        guide.position -= (guide.axis == QLatin1StringView("horizontal") ? offset.y() : offset.x());
    return true;
}

bool trimToContent(Project &project, QString *reason)
{
    Manifest &manifest = project.manifest;
    const QRect canvas(0, 0, manifest.width, manifest.height);
    QRect content;
    for (const LayerRecord &layer : manifest.layers) {
        if (!layer.visible || layer.isGroup)
            continue;
        const auto found = project.images.constFind(layer.id);
        if (found == project.images.constEnd() || found->isNull())
            continue;
        const QImage &image = *found;

        if (layer.transform.rotation == 0 && !layer.transform.flipX && !layer.transform.flipY) {
            // Unrotated: find the opaque sub-rect in the layer's own grid, then place it.
            QRect painted;
            for (int y = 0; y < image.height(); ++y) {
                const uchar *line = image.constScanLine(y);
                for (int x = 0; x < image.width(); ++x) {
                    if (line[x * 4 + 3] == 0)
                        continue;
                    painted = painted.isNull() ? QRect(x, y, 1, 1) : painted.united(QRect(x, y, 1, 1));
                }
            }
            if (painted.isNull())
                continue;
            const QRectF mapped = layer.transform.localToDocument().mapRect(QRectF(painted));
            content = content.isNull() ? mapped.toAlignedRect() : content.united(mapped.toAlignedRect());
            continue;
        }

        // Rotated or flipped: map each painted pixel through its transform.
        bool invertible = false;
        const QTransform inverse = layer.transform.localToDocument().inverted(&invertible);
        if (!invertible)
            continue;
        for (int y = 0; y < image.height(); ++y) {
            const uchar *line = image.constScanLine(y);
            for (int x = 0; x < image.width(); ++x) {
                if (line[x * 4 + 3] == 0)
                    continue;
                const QPointF document = layer.transform.localToDocument().map(QPointF(x + 0.5, y + 0.5));
                const QPoint pixel(int(std::floor(document.x())), int(std::floor(document.y())));
                content = content.isNull() ? QRect(pixel, QSize(1, 1)) : content.united(QRect(pixel, QSize(1, 1)));
            }
        }
    }

    if (content.isNull()) {
        if (reason)
            *reason = QStringLiteral("Nothing is painted, so there is nothing to trim to.");
        return false;
    }
    const QRect target = content.intersected(canvas);
    if (target.isEmpty() || target == canvas) {
        if (reason)
            *reason = QStringLiteral("The content already fills the canvas.");
        return false;
    }
    return cropCanvas(project, target, reason);
}

void flipLayer(LayerRecord &layer, QImage &pixels, bool horizontal)
{
    Q_UNUSED(layer);
    if (pixels.isNull())
        return;
    pixels = pixels.mirrored(horizontal, !horizontal);
}

void flipLayerPixels(Project &project, QUuid id, bool horizontal)
{
    const auto image = project.images.find(id);
    if (image == project.images.end())
        return;
    const auto index = layerIndex(project.manifest);
    const int at = index.value(id, -1);
    if (at < 0)
        return;
    flipLayer(project.manifest.layers[at], *image, horizontal);
    // The 16-bit pixels are the same picture at more depth, so they turn with it.
    if (const auto deep = project.deep.find(id); deep != project.deep.end() && !deep->isNull())
        *deep = deep->mirrored(horizontal, !horizontal);
}
void flipCanvas(Project &project, bool horizontal)
{
    Manifest &manifest = project.manifest;
    for (LayerRecord &layer : manifest.layers) {
        if (const auto found = project.images.find(layer.id); found != project.images.end())
            *found = found->mirrored(horizontal, !horizontal);
        // The 16-bit pixels mirror with them, so the layer keeps one picture at two depths.
        if (const auto deep = project.deep.find(layer.id); deep != project.deep.end() && !deep->isNull())
            *deep = deep->mirrored(horizontal, !horizontal);
        // Its placement mirrors across the canvas's middle, and a rotation turns the other way.
        if (horizontal) {
            layer.transform.origin.setX(manifest.width - layer.transform.origin.x() - layer.transform.size.width());
            layer.transform.rotation = -layer.transform.rotation;
            layer.transform.flipX = !layer.transform.flipX;
        } else {
            layer.transform.origin.setY(manifest.height - layer.transform.origin.y() - layer.transform.size.height());
            layer.transform.rotation = -layer.transform.rotation;
            layer.transform.flipY = !layer.transform.flipY;
        }
        if (const auto found = project.masks.find(layer.id); found != project.masks.end())
            *found = found->mirrored(horizontal, !horizontal);
    }
}

Selection rotateSelection(const Selection &selection, int degrees, QSize newDocument)
{
    const int normalized = ((degrees % 360) + 360) % 360;
    if (!selection.isActive())
        return Selection::everything(newDocument);
    if (normalized == 0)
        return selection;

    // A quarter turn is exact, so the coverage is turned and lands on the new canvas as it is.
    QTransform transform;
    transform.rotate(normalized);
    QImage turned = selection.coverage().transformed(transform);
    if (turned.size() != newDocument) {
        // A rounding-sized disagreement is fitted rather than cropped, so a selection on an edge is
        // not quietly trimmed away.
        QImage fitted(newDocument, QImage::Format_Grayscale8);
        fitted.fill(0);
        QPainter painter(&fitted);
        painter.drawImage(0, 0, turned);
        turned = fitted;
    }
    return Selection::fromCoverage(turned);
}
bool rotateCanvasBy(Project &project, double degrees, QString *reason)
{
    Manifest &manifest = project.manifest;
    // Fold the angle into (-180, 180]; a turn past that is the same picture turned the other way.
    double angle = std::fmod(degrees, 360.0);
    if (angle > 180.0)
        angle -= 360.0;
    if (angle < -180.0)
        angle += 360.0;
    if (std::abs(angle) < 1e-9) {
        if (reason)
            *reason = QStringLiteral("A rotation of zero would not change anything.");
        return false;
    }

    const double width = manifest.width;
    const double height = manifest.height;
    const QPointF centre(width / 2.0, height / 2.0);
    const QTransform turn = QTransform().rotate(angle);

    // The canvas becomes the bounding box of its own four corners after the turn, so nothing the
    // document holds ends up outside it. The box is then moved to start at the origin.
    const QPointF corners[4] = { QPointF(0, 0), QPointF(width, 0), QPointF(width, height),
                                 QPointF(0, height) };
    double minX = 0, minY = 0, maxX = 0, maxY = 0;
    for (int at = 0; at < 4; ++at) {
        const QPointF turned = turn.map(corners[at] - centre) + centre;
        minX = at == 0 ? turned.x() : std::min(minX, turned.x());
        maxX = at == 0 ? turned.x() : std::max(maxX, turned.x());
        minY = at == 0 ? turned.y() : std::min(minY, turned.y());
        maxY = at == 0 ? turned.y() : std::max(maxY, turned.y());
    }
    const QPointF shift(std::round(-minX), std::round(-minY));
    const auto moved = [&](const QPointF &point) {
        return turn.map(point - centre) + centre + shift;
    };

    for (LayerRecord &layer : manifest.layers) {
        const QPointF layerCentre(layer.transform.origin.x() + layer.transform.size.width() / 2.0,
                                  layer.transform.origin.y() + layer.transform.size.height() / 2.0);
        const QPointF placed = moved(layerCentre);
        layer.transform.origin = QPointF(placed.x() - layer.transform.size.width() / 2.0,
                                         placed.y() - layer.transform.size.height() / 2.0);
        layer.transform.rotation += angle;
        if (layer.maskPlacement) {
            const QPointF maskCentre(layer.maskPlacement->origin.x()
                                         + layer.maskPlacement->size.width() / 2.0,
                                     layer.maskPlacement->origin.y()
                                         + layer.maskPlacement->size.height() / 2.0);
            const QPointF maskPlaced = moved(maskCentre);
            layer.maskPlacement->origin = QPointF(maskPlaced.x() - layer.maskPlacement->size.width() / 2.0,
                                                  maskPlaced.y() - layer.maskPlacement->size.height() / 2.0);
        }
    }

    manifest.width = int(std::lround(maxX - minX));
    manifest.height = int(std::lround(maxY - minY));
    return true;
}
bool rotateCanvas(Project &project, int degrees, QString *reason)
{
    Manifest &manifest = project.manifest;
    const int normalized = ((degrees % 360) + 360) % 360;
    if (normalized != 90 && normalized != 180 && normalized != 270) {
        if (reason)
            *reason = QStringLiteral("Only quarter turns are exact: rotate by 90, 180 or 270.");
        return false;
    }

    const double width = manifest.width;
    const double height = manifest.height;
    for (LayerRecord &layer : manifest.layers) {
        // The layer turns with the canvas: its centre moves about the canvas centre, and its own
        // angle gains the quarter turn. Its pixels are untouched, so nothing is resampled.
        const QPointF centre(layer.transform.origin.x() + layer.transform.size.width() / 2.0,
                             layer.transform.origin.y() + layer.transform.size.height() / 2.0);
        QPointF moved;
        switch (normalized) {
        case 90: moved = QPointF(height - centre.y(), centre.x()); break;
        case 180: moved = QPointF(width - centre.x(), height - centre.y()); break;
        default: moved = QPointF(centre.y(), width - centre.x()); break;
        }
        layer.transform.origin = QPointF(moved.x() - layer.transform.size.width() / 2.0,
                                         moved.y() - layer.transform.size.height() / 2.0);
        layer.transform.rotation += normalized;
        if (layer.maskPlacement) {
            const QPointF maskCentre(layer.maskPlacement->origin.x() + layer.maskPlacement->size.width() / 2.0,
                                     layer.maskPlacement->origin.y() + layer.maskPlacement->size.height() / 2.0);
            QPointF maskMoved;
            switch (normalized) {
            case 90: maskMoved = QPointF(height - maskCentre.y(), maskCentre.x()); break;
            case 180: maskMoved = QPointF(width - maskCentre.x(), height - maskCentre.y()); break;
            default: maskMoved = QPointF(maskCentre.y(), width - maskCentre.x()); break;
            }
            layer.maskPlacement->origin = QPointF(maskMoved.x() - layer.maskPlacement->size.width() / 2.0,
                                                 maskMoved.y() - layer.maskPlacement->size.height() / 2.0);
        }
    }

    // A guide turns with the canvas: a row becomes a column and the other way round.
    for (Guide &guide : manifest.guides) {
        const bool row = guide.axis == QLatin1StringView("horizontal");
        if (normalized == 180) {
            guide.position = (row ? height : width) - guide.position;
            continue;
        }
        const double position = guide.position;
        if (normalized == 90) {
            guide.axis = row ? QStringLiteral("vertical") : QStringLiteral("horizontal");
            guide.position = row ? height - position : position;
        } else {
            guide.axis = row ? QStringLiteral("vertical") : QStringLiteral("horizontal");
            guide.position = row ? position : width - position;
        }
    }

    if (normalized != 180) {
        manifest.width = int(height);
        manifest.height = int(width);
    }
    return true;
}

} // namespace comp
