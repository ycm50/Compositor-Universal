#include "Masks.h"

#include <QPainter>

#include "Layers.h"
#include <QVector>

#include <algorithm>
#include <cmath>

namespace comp {
namespace {

LayerRecord *findLayer(Project &project, QUuid id)
{
    for (LayerRecord &layer : project.manifest.layers) {
        if (layer.id == id)
            return &layer;
    }
    return nullptr;
}

QSize layerSize(const Project &project, const LayerRecord &layer)
{
    const QImage image = project.images.value(layer.id);
    if (!image.isNull())
        return image.size();
    const int width = std::max(1, int(std::lround(layer.transform.size.width())));
    const int height = std::max(1, int(std::lround(layer.transform.size.height())));
    return QSize(width, height);
}

} // namespace

bool addMask(Project &project, QUuid layerId, bool fromSelection, const Selection *selection, QString *reason)
{
    LayerRecord *layer = findLayer(project, layerId);
    if (!layer) {
        if (reason)
            *reason = QStringLiteral("That layer is not there.");
        return false;
    }
    if (layer->isGroup) {
        if (reason)
            *reason = QStringLiteral("Folders are masked on their own, without a raster mask for now.");
        return false;
    }
    if (!layer->maskFile.isEmpty()) {
        if (reason)
            *reason = QStringLiteral("That layer already has a mask.");
        return false;
    }
    const QSize size = layerSize(project, *layer);

    QImage mask(size, QImage::Format_Grayscale8);
    if (fromSelection && selection && selection->isActive()) {
        // The selection is in document pixels; the mask is in the layer's own grid.
        mask.fill(0);
        QPainter painter(&mask);
        bool invertible = false;
        const QTransform inverse = layer->transform.localToDocument().inverted(&invertible);
        if (invertible) {
            painter.setTransform(inverse);
            painter.drawImage(0, 0, selection->coverage());
        }
        painter.end();
    } else {
        mask.fill(255);
    }

    layer->maskFile = uuidString(layer->id) + QStringLiteral(".mask.png");
    layer->maskEnabled = true;
    layer->maskLinked = true;
    layer->maskPlacement.reset();
    project.masks.insert(layer->id, mask);
    return true;
}

bool deleteMask(Project &project, QUuid layerId)
{
    LayerRecord *layer = findLayer(project, layerId);
    if (!layer || layer->maskFile.isEmpty())
        return false;
    layer->maskFile.clear();
    layer->maskEnabled = true;
    layer->maskLinked = true;
    layer->maskPlacement.reset();
    project.masks.remove(layerId);
    return true;
}

bool invertMask(Project &project, QUuid layerId)
{
    LayerRecord *layer = findLayer(project, layerId);
    if (!layer || layer->maskFile.isEmpty())
        return false;
    auto found = project.masks.find(layerId);
    if (found == project.masks.end())
        return false;
    QImage mask = found->convertToFormat(QImage::Format_Grayscale8);
    for (int y = 0; y < mask.height(); ++y) {
        uchar *line = mask.scanLine(y);
        for (int x = 0; x < mask.width(); ++x)
            line[x] = uchar(255 - line[x]);
    }
    *found = mask;
    return true;
}

bool applyMask(Project &project, QUuid layerId)
{
    LayerRecord *layer = findLayer(project, layerId);
    if (!layer || layer->maskFile.isEmpty())
        return false;
    auto maskFound = project.masks.find(layerId);
    auto imageFound = project.images.find(layerId);
    if (maskFound == project.masks.end() || imageFound == project.images.end())
        return false;

    QImage mask = maskFound->convertToFormat(QImage::Format_Grayscale8);
    QImage &pixels = *imageFound;
    if (pixels.format() != QImage::Format_RGBA8888)
        pixels = pixels.convertToFormat(QImage::Format_RGBA8888);
    if (mask.size() != pixels.size())
        mask = mask.scaled(pixels.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                   .convertToFormat(QImage::Format_Grayscale8);

    for (int y = 0; y < pixels.height(); ++y) {
        uchar *line = pixels.scanLine(y);
        const uchar *maskLine = mask.constScanLine(y);
        for (int x = 0; x < pixels.width(); ++x)
            line[x * 4 + 3] = uchar((line[x * 4 + 3] * maskLine[x] + 127) / 255);
    }
    return deleteMask(project, layerId);
}

bool setMaskEnabled(Project &project, QUuid layerId, bool enabled)
{
    LayerRecord *layer = findLayer(project, layerId);
    if (!layer || layer->maskFile.isEmpty())
        return false;
    layer->maskEnabled = enabled;
    return true;
}

bool setMaskLinked(Project &project, QUuid layerId, bool linked)
{
    const auto index = layerIndex(project.manifest);
    const int at = index.value(layerId, -1);
    if (at < 0)
        return false;
    LayerRecord &layer = project.manifest.layers[at];
    if (layer.maskFile.isEmpty())
        return false;
    if (linked) {
        // Linked again: the mask has no placement of its own, so it follows the layer.
        layer.maskPlacement.reset();
    } else if (!layer.maskPlacement) {
        // Let loose: it keeps the placement it has now, which is where the layer is, so nothing
        // jumps at the moment the chain is broken.
        layer.maskPlacement = layer.transform;
    }
    layer.maskLinked = linked;
    return true;
}
QImage *maskFor(Project &project, QUuid layerId)
{
    LayerRecord *layer = findLayer(project, layerId);
    if (!layer || layer->maskFile.isEmpty())
        return nullptr;
    auto found = project.masks.find(layerId);
    if (found == project.masks.end())
        return nullptr;
    return &*found;
}

bool hasMask(const Project &project, QUuid layerId)
{
    const auto found = project.masks.constFind(layerId);
    return found != project.masks.constEnd() && !found->isNull();
}

std::optional<QImage> maskAloneImage(const Project &project, QUuid layerId)
{
    const auto found = project.masks.constFind(layerId);
    if (found == project.masks.constEnd() || found->isNull())
        return std::nullopt;
    const auto index = layerIndex(project.manifest);
    const int at = index.value(layerId, -1);
    if (at < 0)
        return std::nullopt;
    const LayerRecord &layer = project.manifest.layers[at];

    // Nothing shows where the mask hides: the canvas starts black, and the mask itself is the gray
    // that says how much of the layer comes through.
    QImage canvas(project.manifest.width, project.manifest.height, QImage::Format_RGBA8888);
    canvas.fill(Qt::black);
    // A mask can be placed on its own; otherwise it sits where the layer does.
    const Transform placement = layer.maskPlacement.value_or(layer.transform);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.setTransform(placement.localToDocument());
    painter.drawImage(QRectF(0, 0, placement.size.width(), placement.size.height()),
                      found->convertToFormat(QImage::Format_Grayscale8));
    painter.end();
    return canvas;
}
bool blurMask(Project &project, QUuid layerId, double radius, QString *reason)
{
    QImage *mask = maskFor(project, layerId);
    if (!mask) {
        if (reason)
            *reason = QStringLiteral("That layer has no mask.");
        return false;
    }
    if (mask->isNull()) {
        if (reason)
            *reason = QStringLiteral("The mask is empty.");
        return false;
    }
    if (radius <= 0.0)
        return true;
    const double sigma = std::max(0.1, radius / 2.0);
    const int reach = std::clamp(int(std::ceil(sigma * 3.0)), 1, 256);

    QVector<double> weights;
    weights.resize(reach * 2 + 1);
    double total = 0;
    for (int offset = -reach; offset <= reach; ++offset) {
        const double value = std::exp(-(offset * offset) / (2.0 * sigma * sigma));
        weights[offset + reach] = value;
        total += value;
    }
    for (double &weight : weights)
        weight /= total;

    if (mask->format() != QImage::Format_Grayscale8)
        *mask = mask->convertToFormat(QImage::Format_Grayscale8);
    const int width = mask->width();
    const int height = mask->height();

    // Horizontal pass into a scratch image, then vertical back into the mask.
    QImage scratch(width, height, QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        const uchar *line = mask->constScanLine(y);
        uchar *out = scratch.scanLine(y);
        for (int x = 0; x < width; ++x) {
            double sum = 0;
            for (int offset = -reach; offset <= reach; ++offset) {
                const int at = std::clamp(x + offset, 0, width - 1);
                sum += line[at] * weights[offset + reach];
            }
            out[x] = uchar(std::clamp(int(std::lround(sum)), 0, 255));
        }
    }
    for (int y = 0; y < height; ++y) {
        uchar *out = mask->scanLine(y);
        for (int x = 0; x < width; ++x) {
            double sum = 0;
            for (int offset = -reach; offset <= reach; ++offset) {
                const int at = std::clamp(y + offset, 0, height - 1);
                sum += scratch.constScanLine(at)[x] * weights[offset + reach];
            }
            out[x] = uchar(std::clamp(int(std::lround(sum)), 0, 255));
        }
    }
    return true;
}

std::optional<Selection> selectionFromMask(const Project &project, QUuid layerId)
{
    const auto found = project.masks.constFind(layerId);
    if (found == project.masks.constEnd() || found->isNull())
        return std::nullopt;
    for (const LayerRecord &layer : project.manifest.layers) {
        if (layer.id != layerId)
            continue;
        // The mask lives in the layer's grid, so it is mapped into document space on the way out.
        QImage coverage = found->convertToFormat(QImage::Format_Grayscale8);
        if (layer.transform.size.width() > 0 && layer.transform.size.height() > 0) {
            const QSize target(std::max(1, int(std::lround(layer.transform.size.width()))),
                               std::max(1, int(std::lround(layer.transform.size.height()))));
            if (coverage.size() != target)
                coverage = coverage.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
        QImage document(project.manifest.width, project.manifest.height, QImage::Format_Grayscale8);
        document.fill(0);
        QPainter painter(&document);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setTransform(layer.transform.localToDocument());
        painter.drawImage(0, 0, coverage);
        painter.end();
        return Selection::fromCoverage(document);
    }
    return std::nullopt;
}

bool canPaintOn(const Project &project, QUuid layerId, bool onMask)
{
    const int at = layerIndex(project.manifest).value(layerId, -1);
    if (at < 0)
        return false;
    const LayerRecord &layer = project.manifest.layers.at(at);
    if (layer.isGroup || !layer.visible)
        return false;
    if (!onMask)
        return true;
    if (!project.masks.contains(layerId))
        return false;
    return layer.maskEnabled;
}
} // namespace comp