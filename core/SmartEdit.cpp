#include "SmartEdit.h"

#include <QPainter>

namespace comp {
namespace {

/// The selection's coverage in the layer's own grid, 255 where the edit applies.
QImage holeFor(const QImage &layerPixels, const Selection &selection, const Transform &placement)
{
    QImage hole(layerPixels.size(), QImage::Format_Grayscale8);
    hole.fill(0);
    if (!selection.isActive())
        return hole;
    QPainter painter(&hole);
    bool invertible = false;
    const QTransform inverse = placement.localToDocument().inverted(&invertible);
    if (invertible) {
        painter.setTransform(inverse);
        painter.drawImage(0, 0, selection.coverage());
    }
    painter.end();
    return hole;
}

} // namespace

bool SmartEdit::begin(const QImage &layerPixels, FilterKind kind, const FilterSettings &settings,
                      const Selection &selection, const Transform &placement, QString *reason)
{
    cancel();
    if (layerPixels.isNull()) {
        m_error = QStringLiteral("That layer has no pixels to edit.");
        if (reason)
            *reason = m_error;
        return false;
    }
    m_original = layerPixels.format() == QImage::Format_RGBA8888_Premultiplied
        ? layerPixels
        : layerPixels.convertToFormat(QImage::Format_RGBA8888_Premultiplied);

    if (kind == FilterKind::ContentAwareFill) {
        m_hole = holeFor(m_original, selection, placement);
        bool any = false;
        for (int y = 0; y < m_hole.height() && !any; ++y) {
            const uchar *line = m_hole.constScanLine(y);
            for (int x = 0; x < m_hole.width(); ++x) {
                if (line[x] != 0) {
                    any = true;
                    break;
                }
            }
        }
        if (!any) {
            // Without a selection there is no hole, which means nothing to reconstruct: the same
            // refusal the original makes when there is no source.
            m_error = QStringLiteral("Select the area to fill first.");
            if (reason)
                *reason = m_error;
            return false;
        }
    }

    m_preview = m_original;
    FilterSettings applied = settings;
    if (kind == FilterKind::ContentAwareFill)
        applied.holeMask = &m_hole;
    QString filterReason;
    if (!applyFilter(kind, m_preview, applied, &filterReason)) {
        m_preview = QImage();
        m_error = filterReason.isEmpty() ? QStringLiteral("The edit could not be previewed.") : filterReason;
        if (reason)
            *reason = m_error;
        return false;
    }
    m_active = true;
    m_error.clear();
    return true;
}

bool SmartEdit::commit(QImage &layerPixels)
{
    if (!m_active || m_preview.isNull())
        return false;
    layerPixels = m_preview.format() == QImage::Format_RGBA8888
        ? m_preview
        : m_preview.convertToFormat(QImage::Format_RGBA8888);
    cancel();
    return true;
}

void SmartEdit::cancel()
{
    m_active = false;
    m_original = QImage();
    m_preview = QImage();
    m_hole = QImage();
}

} // namespace comp
