#pragma once
//
// The Gradient tool: colors laid down along a line (or out from a point).
//
// Rendering is plain per-pixel work on straight RGBA, so the same code fills a layer, a mask or a
// selection-limited area.

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QSize>
#include <QVector>

namespace comp {

enum class GradientKind { Linear, Radial };

struct GradientStop {
    double position = 0; // 0…1
    QColor color;
};

struct GradientSettings {
    GradientKind kind = GradientKind::Linear;
    QVector<GradientStop> stops{{0.0, QColor(0, 0, 0)}, {1.0, QColor(255, 255, 255)}};
    /// How much of the gradient is laid down, 0…1. The number keys set it on the Gradient tool.
    double opacity = 1;
};

/// The gradient alone, as straight RGBA of `size`, drawn from `from` toward `to`.
QImage renderGradient(QSize size, const QPointF &from, const QPointF &to, const GradientSettings &settings);

/// Paints the gradient into `pixels` (straight RGBA) over `pixels`' own content, capped where
/// `limit` (8-bit gray, same size) is partial — a selection, in the layer's own grid.
void fillGradient(QImage &pixels, const QPointF &from, const QPointF &to, const GradientSettings &settings,
                  const QImage *limit = nullptr);

} // namespace comp
