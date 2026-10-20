#include "Pixels.h"

#include "Layers.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace comp {
namespace {

/// The selection's coverage in the layer's own grid, at the layer's own size.
QImage coverageForLayer(const Project &project, const LayerRecord &layer, const Selection &selection)
{
    const QImage image = project.images.value(layer.id);
    QImage coverage(image.size(), QImage::Format_Grayscale8);
    coverage.fill(0);
    if (!selection.isActive() || image.isNull()) {
        coverage.fill(255); // no selection: everything is covered
        return coverage;
    }
    QPainter painter(&coverage);
    bool invertible = false;
    const QTransform inverse = layer.transform.localToDocument().inverted(&invertible);
    if (invertible) {
        painter.setTransform(inverse);
        painter.drawImage(0, 0, selection.coverage());
    }
    painter.end();
    return coverage;
}

} // namespace

void PixelClipboard::clear()
{
    pixels = QImage();
    origin = QPoint();
}

PixelClipboard copySelection(Project &project, QUuid layerId, const Selection &selection, bool cut)
{
    PixelClipboard clipboard;
    int index = -1;
    for (int at = 0; at < project.manifest.layers.size(); ++at) {
        if (project.manifest.layers[at].id == layerId)
            index = at;
    }
    if (index < 0)
        return clipboard;
    const LayerRecord &layer = project.manifest.layers[index];
    auto found = project.images.find(layerId);
    if (found == project.images.end() || found->isNull())
        return clipboard;

    QImage &pixels = *found;
    if (pixels.format() != QImage::Format_RGBA8888)
        pixels = pixels.convertToFormat(QImage::Format_RGBA8888);
    const QImage coverage = coverageForLayer(project, layer, selection);

    // The part of the layer the selection touches, so the clipboard is no larger than it must be.
    QRect touched;
    for (int y = 0; y < coverage.height(); ++y) {
        const uchar *line = coverage.constScanLine(y);
        for (int x = 0; x < coverage.width(); ++x) {
            if (line[x] != 0)
                touched = touched.isNull() ? QRect(x, y, 1, 1) : touched.united(QRect(x, y, 1, 1));
        }
    }
    if (touched.isNull())
        return clipboard;

    QImage copied(touched.size(), QImage::Format_RGBA8888);
    copied.fill(Qt::transparent);
    for (int y = 0; y < copied.height(); ++y) {
        const uchar *source = pixels.constScanLine(touched.top() + y) + touched.left() * 4;
        const uchar *self = coverage.constScanLine(touched.top() + y) + touched.left();
        uchar *out = copied.scanLine(y);
        for (int x = 0; x < copied.width(); ++x) {
            const int share = self[x];
            out[x * 4 + 0] = source[x * 4 + 0];
            out[x * 4 + 1] = source[x * 4 + 1];
            out[x * 4 + 2] = source[x * 4 + 2];
            out[x * 4 + 3] = uchar((source[x * 4 + 3] * share + 127) / 255);
        }
    }
    clipboard.pixels = copied;
    // Where that piece sits in the document, once the layer's placement is taken into account.
    const QPointF document = layer.transform.localToDocument().map(QPointF(touched.topLeft()));
    clipboard.origin = document.toPoint();

    if (cut) {
        for (int y = 0; y < pixels.height(); ++y) {
            uchar *line = pixels.scanLine(y);
            const uchar *self = coverage.constScanLine(y);
            for (int x = 0; x < pixels.width(); ++x) {
                if (self[x] == 0)
                    continue;
                line[x * 4 + 3] = uchar((line[x * 4 + 3] * (255 - self[x]) + 127) / 255);
            }
        }
    }
    return clipboard;
}

QUuid pastePixels(Project &project, const PixelClipboard &clipboard, QPoint offset)
{
    if (clipboard.isEmpty())
        return {};
    const QPointF origin(clipboard.origin + offset);
    // The id, not a reference: the layer list can move when the vector grows.
    return addRasterLayer(project, QStringLiteral("Pasted Pixels"), clipboard.pixels, origin).id;
}

} // namespace comp
